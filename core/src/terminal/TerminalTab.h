#pragma once

#include "terminal/TerminalProfile.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTitle.h"

#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

namespace faifocode {

class TerminalView;
struct ThemePalette;
struct ColorScheme;

class TerminalTab final : public QWidget {
    Q_OBJECT

  public:
    explicit TerminalTab(const QString& workingDirectory, const QString& commandPath = {},
                         QWidget* parent = nullptr);
    ~TerminalTab() override;

    [[nodiscard]] QString workingDirectory() const;
    [[nodiscard]] QString title() const;
    // How the user named the tab. A custom title stays when a program sets its own. In a
    // FaifoTerm window these belong to the tab's TerminalPaneArea: set them there.
    [[nodiscard]] const TerminalTitleSettings& titleSettings() const { return titleSettings_; }
    void setTitleSettings(const TerminalTitleSettings& settings);
    // The shell ended and was not started again: title() then says how.
    [[nodiscard]] bool hasExited() const { return titleSource_.exitCode.has_value(); }
    [[nodiscard]] const TerminalSession& session() const { return session_; }
    [[nodiscard]] TerminalView* view() const noexcept;

    void start();
    void setDirectoryBeforeStart(const QString& path);
    // Shows saved text above `divider` and the new shell's first prompt (Resume, #613).
    void setTextBeforeStart(TerminalText text, const QString& divider);
    // The text is not in the session yet.
    [[nodiscard]] bool textIsWaiting() const { return !pendingText_.lines.isEmpty(); }
    [[nodiscard]] bool isRunning() const { return session_.isRunning(); }
    // The scrollback limit applies at once; what the tab runs applies from its next start or
    // restart. The owner draws the profile's colors and text (applyColorScheme, setTypography),
    // since both depend on the app too. A tab without a profile runs the login shell.
    void setProfile(const TerminalProfile& profile);
    [[nodiscard]] QString profileId() const { return profileId_; }
    bool restart();
    void stop();
    // Types `text` at the prompt as a paste, without Return, so the user decides to run it. Text
    // typed before the shell is ready waits for its prompt: sent earlier, the terminal echoes
    // it and the shell's line editor then draws it again.
    void typeText(const QString& text);
    void applyTheme(const ThemePalette& palette);
    void applyColorScheme(const ColorScheme& scheme);
    void setTypography(int fontSizePixels, int lineHeightPixels, const QString& fontFamily = {});

  signals:
    void titleChanged(const QString& title);
    void statusMessageRequested(const QString& message);
    // The shell ended by itself; the tab stays until its owner closes it.
    void exited(int exitCode);
    // What the shell says about itself (TerminalSession): the folder it is in now, empty while it
    // is on another computer, and the end of a command. Shells without the marks say neither.
    void directoryChanged(const QString& directory);
    void commandFinished();

  private:
    void setProgramTitle(const QString& title);
    void refreshTitle();
    void readRunningCommand();
    [[nodiscard]] QByteArray commandForPath(const QString& path);
    void typePendingTextWhenReady();
    [[nodiscard]] bool powerShellPromptVisible() const;

    TerminalSession session_;
    QString profileId_;
    TerminalLaunch launch_;
    TerminalView* terminal_{nullptr};
    QString workingDirectory_;
    QString pendingCommandPath_;
    QByteArray pendingRun_; // A run command waiting for the shell's first prompt.
    QString pendingTypedText_;
    TerminalText pendingText_;
    QString pendingDivider_;
    QTimer promptSettled_;
    QTimer runQuiet_;
    QTimer runDeadline_;
    QElapsedTimer sinceStart_;
    bool shellReady_{false};
    TerminalTitleSettings titleSettings_;
    TerminalTitleSource titleSource_;
    QString title_;
    bool started_{false};
};

} // namespace faifocode
