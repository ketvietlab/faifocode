#pragma once

#include <QMainWindow>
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
// its own profile (TerminalProfileStore). faifo::Style must be installed on the application.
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

    void addTab(const QString& workingDirectory, const QString& commandPath = {},
                const QString& profileId = {});
    // Changes a running pane: what it starts applies from its next start, the rest at once.
    void setTabProfile(TerminalTab* tab, const QString& profileId);
    // The session the menus and the Inspector act on: the focused pane of the current tab.
    [[nodiscard]] TerminalTab* currentTab() const;
    [[nodiscard]] TerminalPaneArea* currentPanes() const;
    // The user's own window title. Empty: the window is named after its current tab.
    [[nodiscard]] const QString& customTitle() const { return customTitle_; }
    void setCustomTitle(const QString& title);
    void toggleInspector();
    [[nodiscard]] bool inspectorVisible() const;

  signals:
    void newWindowRequested(const QString& workingDirectory, const QString& profileId);
    // currentTab() is another session now: another tab, or another pane of the same tab.
    void currentTabChanged();

  protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private:
    // Without a tab, for the constructors above.
    TerminalWindow(SecureKeyboardEntry* secureEntry, QWidget* parent);
    TerminalPaneArea* insertTab(TerminalPaneTree layout, const QString& commandPath = {});
    void createMenus();
    void createSecureEntryIndicator(QWidget* actions);
    void showSecureEntryHelp();
    void listProfiles(QMenu* menu, bool markCurrent,
                      const std::function<void(const QString&)>& chosen);
    void createPaneMenu(QMenu* viewMenu);
    void openTab(const QString& profileId = {});
    void closeTab(int index);
    TerminalTab* createPane(const TerminalPaneSpec& spec, const QString& commandPath,
                            QWidget* parent);
    void splitPane(Qt::Orientation orientation);
    // Closes the tab with its last pane.
    void closePane(TerminalTab* pane);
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
    // A tab and its window are named after the focused pane.
    void updateTabTitle(int index);
    void updateWindowTitle();
    void updateZoomAction();

    QTabWidget* tabs_{nullptr};
    TerminalInspector* inspector_{nullptr}; // Built the first time it opens.
    QString customTitle_;
    faifo::Button* showAllPanes_{nullptr};
    SecureKeyboardEntry* secureEntry_{nullptr};
    QString workingDirectory_;
    int zoomPixels_{0}; // Bigger and Smaller Text, over each profile's size.
};

} // namespace faifocode
