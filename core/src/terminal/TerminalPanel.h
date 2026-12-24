#pragma once

#include "terminal/PtyBackend.h"
#include "terminal/TerminalCommandBlock.h"
#include "ui/Theme.h"
#include <QList>
#include <QWidget>
#include <functional>
#include <memory>

class QTabWidget;
class QAbstractButton;

namespace faifocode {

class TerminalAttention;
class TerminalTab;
class TerminalView;
struct ThemePalette;

class TerminalPanel final : public QWidget {
    Q_OBJECT

  public:
    // Makes the backend of each new tab; without one, a tab runs a shell of this computer.
    using BackendFactory = std::function<std::unique_ptr<PtyBackend>()>;
    explicit TerminalPanel(QWidget* parent = nullptr, BackendFactory backends = {});

    void start(const QString& workingDirectory);
    // Shows a terminal that `backend` leads to: in the current tab while that one has not
    // started, otherwise in a new one.
    void open(const QString& workingDirectory, std::unique_ptr<PtyBackend> backend);
    // Ends every shell of the panel, as closing its tabs does.
    void stop();
    void focusTerminal();
    void applyTheme(const ThemePalette& palette);
    void applyColorScheme(const ColorScheme& scheme);
    void setTypography(int fontSizePixels, int lineHeightPixels, const QString& fontFamily = {});
    // What the host adds to the menu of a command, in every tab (TerminalView::setCommandActions).
    void setCommandActions(const QList<TerminalCommandAction>& actions);
    // The same for the selection (TerminalView::setSelectionActions).
    void setSelectionActions(const QList<TerminalSelectionAction>& actions);
    [[nodiscard]] bool isSessionRunning() const;
    // Types `text` into the current tab without running it (TerminalTab::typeText).
    void typeText(const QString& text);
    // The same in a new tab, since the current one may be running vim or another program. A
    // panel with no tab yet types into its first.
    void typeTextInNewTab(const QString& text);
    // One shell and no tab bar or toolbar, for a host that already gives each terminal its own
    // tab (the Agent Workspace content pane). Find, Clear and Restart stay on the terminal's
    // context menu and shortcuts.
    void setSingleSession(bool single);
    [[nodiscard]] bool isSingleSession() const { return singleSession_; }
    // Badges and notifications for commands and bells the user missed (TerminalAttention). Off
    // unless the window that holds the panel asks for them.
    void enableCommandNotices();

  signals:
    void closeRequested();
    void statusMessageRequested(const QString& message);
    // A click on a link to a file, for the editor to open.
    void fileLinkActivated(const QString& path, int line, int column);
    // The user clicked a notification; its tab is already the current one.
    void showRequested();

  private:
    TerminalTab* currentTab() const;
    void addTab(bool start, std::unique_ptr<PtyBackend> backend = {});
    BackendFactory backends_;
    QTabWidget* tabs_{nullptr};
    QWidget* actions_{nullptr};
    TerminalAttention* attention_{nullptr};
    bool singleSession_{false};
    ThemePalette palette_;
    std::shared_ptr<const ColorScheme> scheme_;
    int fontSizePixels_{14};
    int lineHeightPixels_{22};
    QString fontFamily_;
    QString workingDirectory_;
    QList<TerminalCommandAction> commandActions_;
    QList<TerminalSelectionAction> selectionActions_;
};

} // namespace faifocode
