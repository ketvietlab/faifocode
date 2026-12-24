// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "MockLocations.h"
#include "terminal_app/panes/TerminalPaneArea.h"

#include <QMainWindow>
#include <QStringList>

class InspectorWindow;
class QAction;
class QMenu;
class QTabWidget;

namespace faifo {
class Button;
}

namespace faifocode {
class TerminalAttention;
class TerminalTab;
} // namespace faifocode

// What the Inspector shows of the current tab.
struct MockTabDetails final {
    QString customTitle;
    QString automaticTitle; // The tab's title without a custom one.
    QString windowTitle;
    QStringList titleParts;
    QString dimensions;
    QString profileId;
};

// A FaifoTerm window drawn with the Két Qt kit around the shipped terminal tab: the
// menus and shortcuts of core/src/terminal_app/TerminalWindow, document tabs with find, clear
// and restart beside them, and status messages as Két toasts.
class TerminalMockWindow final : public QMainWindow {
    Q_OBJECT

  public:
    explicit TerminalMockWindow(QString workingDirectory, QWidget* parent = nullptr);

    // An empty profile id opens the default profile.
    void addTab(const QString& workingDirectory, const QString& commandPath = {},
                const QString& profileId = {});
    // Labels the newest tab with a made-up location instead of its shell's title.
    void showLocation(const MockLocation& location);
    // Splits the focused pane; the new one runs `commandPath`.
    void splitPane(Qt::Orientation orientation, const QString& commandPath = {});
    // The focused pane of the current tab: what the menus act on.
    [[nodiscard]] faifocode::TerminalTab* currentTab() const;
    [[nodiscard]] faifocode::TerminalPaneArea* currentPanes() const;

    // What badges and pane marks look like: the other tabs and panes report a failed command, a
    // successful one and the bell, in turn.
    void showSampleAttention();

    // The Inspector's side of the window (#610).
    [[nodiscard]] MockTabDetails currentTabDetails() const;
    void setTabTitle(const QString& title);
    void setCustomTitle(const QString& title);
    void setTitleParts(const QStringList& parts);
    void setTabProfile(const QString& profileId);
    InspectorWindow* showInspector();

    // Only the look: the mock never turns on the system's secure input.
    void setSecureKeyboardEntry(bool on);
    // The application menu, drawn by the kit because macOS draws the real one outside the window.
    [[nodiscard]] QMenu* applicationMenuPreview();

  signals:
    void newWindowRequested(const QString& workingDirectory, const QString& profileId);

  private:
    void createMenus();
    faifocode::TerminalTab* createPane(const faifocode::TerminalPaneSpec& spec, QWidget* parent);
    void showTitles();
    void closePane();
    // Lists the profiles after the menu's own entries, again whenever they change.
    template <typename Chosen> void listProfiles(QMenu* menu, bool markCurrent, Chosen chosen);
    void listWorktrees(QMenu* menu);
    [[nodiscard]] QMenu* createTabMenu();
    void closeTab(int index);
    void activateAdjacentTab(int delta);
    void changeFontSize(int delta);
    void applyTheme();
    void applyTypography(faifocode::TerminalTab* tab) const;
    void showStatus(const QString& message);
    [[nodiscard]] QString titleOf(const faifocode::TerminalPaneArea* panes,
                                  bool custom = true) const;
    void showSecureEntryHelp();

    QTabWidget* tabs_;
    faifocode::TerminalAttention* attention_;
    faifo::Button* showAllPanes_;
    InspectorWindow* inspector_ = nullptr;
    QString customTitle_; // The window's own title; empty follows the current tab.
    QWidget* secureIndicator_ = nullptr;
    QAction* aboutAction_ = nullptr;
    QAction* secureAction_ = nullptr;
    QAction* quitAction_ = nullptr;
    QString nextCommand_; // For the pane being created.
    QString workingDirectory_;
    int zoomPixels_ = 0; // Added by Bigger Text to every tab's own size.
};
