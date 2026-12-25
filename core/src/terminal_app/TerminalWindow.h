#pragma once

#include <QList>
#include <QMainWindow>
#include <QPointer>
#include <QString>

#include <functional>

class QCloseEvent;
class QMenu;
class QTabWidget;

namespace faifo {
class Button;
}

namespace faifocode {

class SecureKeyboardEntry;
class TabLocations;
class TerminalAttention;
class TerminalInspector;
class TerminalPaneArea;
class TerminalPaneTree;
class TerminalTab;
struct TerminalPaneSpec;
struct TerminalProfile;
struct TerminalWindowLayout;

// A FaifoTerm window drawn with the Két Qt kit: document tabs with New tab, Find, Clear
// scrollback and Restart beside them, status messages as Két toasts, and colours from Két DS
// tokens. A tab holds one or more panes (TerminalPaneArea), and each pane is a session that follows
// its own profile (TerminalProfileStore). A tab says where its focused pane is in Git
// (TabLocations). faifo::Style must be installed on the application.
class TerminalWindow final : public QMainWindow {
    Q_OBJECT

  public:
    // An empty folder starts where the profile says; an empty profile id is the default profile.
    // Without `secureEntry` (platforms that have no secure input) the window shows neither the
    // Secure Keyboard Entry menu items nor its indicator. It must outlive the window.
    explicit TerminalWindow(const QString& workingDirectory, const QString& commandPath = {},
                            const QString& profileId = {},
                            SecureKeyboardEntry* secureEntry = nullptr, QWidget* parent = nullptr);

    // A saved window (#612), all of its sessions new. A pane whose folder is gone opens in the home
    // folder and says so. The caller places the window.
    explicit TerminalWindow(const TerminalWindowLayout& saved,
                            SecureKeyboardEntry* secureEntry = nullptr, QWidget* parent = nullptr);
    [[nodiscard]] TerminalWindowLayout savedLayout() const;
    // Tab by tab and in reading order, as in savedLayout().
    [[nodiscard]] QList<TerminalTab*> panes() const;
    // Gives the panes behind other tabs or a zoomed pane their size, which they otherwise get when
    // they are first shown. The window must be visible.
    void sizeHiddenPanes();

    TerminalPaneArea* addTab(const QString& workingDirectory, const QString& commandPath = {},
                             const QString& profileId = {});
    // From left to right.
    [[nodiscard]] QList<TerminalPaneArea*> tabs() const;
    // These end what runs in the tab or pane. The window closes with its last tab, and the tab
    // with its last pane.
    void closeTab(TerminalPaneArea* tab);
    void closePane(TerminalTab* pane);
    // Changes a running pane: what it starts applies from its next start, the rest at once.
    void setTabProfile(TerminalTab* tab, const QString& profileId);
    // The session the menus and the Inspector act on: the focused pane of the current tab.
    [[nodiscard]] TerminalTab* currentTab() const;
    [[nodiscard]] TerminalPaneArea* currentPanes() const;
    // What names the current tab, not shortened: its place in Git, or its title.
    [[nodiscard]] QString currentTabTitle() const;
    [[nodiscard]] QString tabTitle(const TerminalPaneArea* tab) const;
    // The user's own window title. Empty: the window is named after its current tab.
    [[nodiscard]] const QString& customTitle() const { return customTitle_; }
    void setCustomTitle(const QString& title);
    void toggleInspector();
    [[nodiscard]] bool inspectorVisible() const;

  signals:
    void newWindowRequested(const QString& workingDirectory, const QString& profileId);
    // currentTab() is another session now: another tab, or another pane of the same tab.
    void currentTabChanged();
    void currentTabTitleChanged();
    // The user opened, closed, moved or renamed something, or chose another profile for it. Output
    // and what the shell says about itself never cause it.
    void arrangementChanged();
    // Its tabs are gone.
    void closed();

  protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private:
    // Without a tab, for the constructors above.
    TerminalWindow(SecureKeyboardEntry* secureEntry, QWidget* parent);
    TerminalPaneArea* insertTab(TerminalPaneTree layout, const QString& commandPath = {});
    void createAttention();
    void createMenus();
    void createSecureEntryIndicator(QWidget* actions);
    void showSecureEntryHelp();
    void createTabMenu();
    // Opens a tab in another worktree of the current tab's repository.
    void addWorktreeMenu(QMenu* parent, const QString& name);
    void listProfiles(QMenu* menu, bool markCurrent,
                      const std::function<void(const QString&)>& chosen);
    void createPaneMenu(QMenu* viewMenu);
    void openTab(const QString& profileId = {});
    void closeTab(int index);
    // TerminalTabClosing.cpp: Close Other Tabs and Close Tabs to the Right, for the current tab.
    enum class TabsToClose { Others, ToTheRight };
    void addCloseTabsActions(QMenu* menu);
    [[nodiscard]] QList<TerminalPaneArea*> tabsToClose(TerminalPaneArea* kept,
                                                       TabsToClose which) const;
    // Asks once when a command may be running in one of them.
    void closeTabs(TerminalPaneArea* kept, TabsToClose which);
    void closeTabs(TerminalPaneArea* kept, const QList<QPointer<TerminalPaneArea>>& closing);
    TerminalTab* createPane(const TerminalPaneSpec& spec, const QString& commandPath,
                            QWidget* parent);
    void splitPane(Qt::Orientation orientation);
    void closeAfterExit(TerminalTab* pane, int exitCode);
    [[nodiscard]] TerminalPaneArea* panesAt(int index) const;
    [[nodiscard]] int indexOfPane(const TerminalTab* pane) const;
    void activateAdjacentTab(int delta);
    void applyProfiles();
    void applyProfile(TerminalTab* tab, const TerminalProfile& profile) const;
    [[nodiscard]] int fontSizeFor(const TerminalProfile& profile) const;
    void restartSession();
    void changeFontSize(int delta);
    void showStatus(const QString& message);
    // After the current tab's label, which follows its focused pane.
    void updateWindowTitle();
    void updateZoomAction();

    QTabWidget* tabs_{nullptr};
    TerminalAttention* attention_{nullptr};
    TabLocations* locations_{nullptr};
    TerminalInspector* inspector_{nullptr}; // Built the first time it opens.
    QString customTitle_;
    faifo::Button* showAllPanes_{nullptr};
    SecureKeyboardEntry* secureEntry_{nullptr};
    QString workingDirectory_;
    int zoomPixels_{0}; // Bigger and Smaller Text, over each profile's size.
};

} // namespace faifocode
