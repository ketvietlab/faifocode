#include "terminal/TerminalTab.h"
#include "terminal/RunCommand.h"
#include "terminal/TerminalNotice.h"

#include "terminal/TerminalView.h"
#include "ui/Theme.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTimer>
#include <QVBoxLayout>

#include <utility>

namespace faifocode {
namespace {

QString displayNameForDirectory(const QString& path) {
    if (QDir::cleanPath(path) == QDir::cleanPath(QDir::homePath())) {
        return QStringLiteral("~");
    }
    const QFileInfo directory(path);
    return directory.fileName().isEmpty() ? directory.absoluteFilePath() : directory.fileName();
}

} // namespace

TerminalTab::TerminalTab(const QString& workingDirectory, const QString& commandPath,
                         QWidget* parent, std::unique_ptr<PtyBackend> backend)
    : QWidget(parent), session_(this, std::move(backend)),
      terminal_(new TerminalView(session_, this)),
      workingDirectory_(
          QDir::cleanPath(workingDirectory.isEmpty() ? QDir::homePath() : workingDirectory)),
      pendingCommandPath_(commandPath), title_(displayNameForDirectory(workingDirectory_)) {
    titleSource_.folderName = title_;
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(terminal_);

    connect(terminal_, &TerminalView::titleChanged, this, &TerminalTab::setProgramTitle);
    connect(terminal_, &TerminalView::statusMessageRequested, this,
            &TerminalTab::statusMessageRequested);
    connect(terminal_, &TerminalView::fileLinkActivated, this, &TerminalTab::fileLinkActivated);
    connect(&session_, &TerminalSession::currentDirectoryChanged, this,
            &TerminalTab::directoryChanged);
    connect(&session_, &TerminalSession::commandFinished, this,
            [this](const TerminalCommand& command) {
                if (command.startedAt >= runTextSentAt_)
                    runTextSentAt_ = {};
                emit commandFinished(command);
            });
    connect(&session_, &TerminalSession::started, this, [this] {
        titleSource_.exitCode.reset();
        titleSource_.ended = false;
        titleSource_.runningCommand.clear();
        setProgramTitle({});
        if (!pendingCommandPath_.isEmpty()) {
            if (const QByteArray command = commandForPath(std::exchange(pendingCommandPath_, {}));
                !command.isEmpty()) {
                // PowerShell's line editor drops what arrives before its first prompt; the
                // other shells keep it in the terminal's input queue.
                if (shellKindFor(session_.shellPath()) == ShellKind::PowerShell) {
                    pendingRun_ = command;
                    runDeadline_.start();
                } else
                    session_.sendBytes(command);
            }
        }
        shellReady_ = false;
        sinceStart_.start();
        typePendingTextWhenReady();
    });
    // The shell is ready once its prompt has been drawn and output has paused.
    promptSettled_.setSingleShot(true);
    promptSettled_.setInterval(150);
    connect(&session_, &TerminalSession::outputReceived, this, [this] {
        if (shellReady_)
            return;
        // A command waiting for PowerShell must not go before its line editor is loaded, which
        // drops input, even if the banner paused. The default prompt shows it; a prompt of the
        // user's own does not, so a longer silence counts as ready too, and the deadline
        // sends it anyway and says so.
        if (!pendingRun_.isEmpty()) {
            if (powerShellPromptVisible())
                promptSettled_.start();
            else
                runQuiet_.start();
            return;
        }
        promptSettled_.start();
    });
    runQuiet_.setSingleShot(true);
    runQuiet_.setInterval(2000);
    connect(&runQuiet_, &QTimer::timeout, this, [this] {
        if (!shellReady_ && !pendingRun_.isEmpty())
            promptSettled_.start(0);
    });
    runDeadline_.setSingleShot(true);
    runDeadline_.setInterval(20000);
    connect(&runDeadline_, &QTimer::timeout, this, [this] {
        if (shellReady_ || pendingRun_.isEmpty())
            return;
        emit statusMessageRequested(
            tr("PowerShell was slow to start; the command was sent anyway. If nothing ran, run "
               "the file again."));
        promptSettled_.start(0);
    });
    connect(&promptSettled_, &QTimer::timeout, this, [this] {
        shellReady_ = true;
        runQuiet_.stop();
        runDeadline_.stop();
        if (!pendingRun_.isEmpty())
            session_.sendBytes(std::exchange(pendingRun_, {}));
        if (!pendingTypedText_.isEmpty())
            session_.sendPaste(std::exchange(pendingTypedText_, {}));
        for (const QString& text : std::exchange(pendingRunTexts_, {}))
            sendRunText(text);
    });
    connect(&session_, &TerminalSession::exited, this, [this](const int exitCode) {
        titleSource_.exitCode = exitCode;
        titleSource_.runningCommand.clear();
        pendingRunTexts_.clear();
        runTextSentAt_ = {};
        refreshTitle();
        emit exited(exitCode);
    });
    connect(&session_, &TerminalSession::bellRequested, this, &TerminalTab::bellRequested);
    connect(&session_, &TerminalSession::commandsChanged, this, [this] {
        readRunningCommand();
        refreshTitle();
    });
    connect(&session_, &TerminalSession::currentDirectoryChanged, this,
            [this](const QString& directory) {
                // Empty on another computer, whose own title usually says so: keep the last one.
                if (directory.isEmpty())
                    return;
                titleSource_.folderName = displayNameForDirectory(directory);
                refreshTitle();
            });
    connect(&session_, &TerminalSession::sizeChanged, this, [this] {
        if (titleSettings_.parts.testFlag(TerminalTitlePart::Dimensions))
            refreshTitle();
    });
    if (!session_.machineName().isEmpty()) {
        // A file of this computer cannot run there.
        pendingCommandPath_.clear();
        connect(&session_, &TerminalSession::failed, this, [this] {
            titleSource_.ended = true;
            titleSource_.runningCommand.clear();
            refreshTitle();
        });
        auto* notice = new TerminalNotice(session_, *this);
        connect(notice, &TerminalNotice::restartRequested, this, &TerminalTab::restart);
    }
}

TerminalTab::~TerminalTab() {
    session_.detach();
    // The view tells the session when it loses the focus, so it goes first.
    delete terminal_;
}

bool TerminalTab::powerShellPromptVisible() const {
    // The screen ends with a prompt such as `PS C:\Users\me>`. A long prompt wraps, so the
    // rows are joined first.
    static const QRegularExpression prompt(QStringLiteral(R"(PS [^>]*>\s*$)"));
    QString text = terminal_->visibleText();
    text.remove(QLatin1Char('\n'));
    return prompt.match(text).hasMatch();
}

QString TerminalTab::workingDirectory() const { return workingDirectory_; }

QString TerminalTab::currentDirectory() const {
    return started_ && !starting_ ? session_.currentDirectory() : workingDirectory_;
}

QString TerminalTab::title() const { return title_; }

TerminalView* TerminalTab::view() const noexcept { return terminal_; }

void TerminalTab::setDirectoryBeforeStart(const QString& path) {
    if (started_)
        return;
    workingDirectory_ = QDir::cleanPath(path.isEmpty() ? QDir::homePath() : path);
    titleSource_.folderName = displayNameForDirectory(workingDirectory_);
    setProgramTitle({});
}

void TerminalTab::setTextBeforeStart(TerminalText text, const QString& divider) {
    if (session_.isRunning())
        return;
    pendingText_ = std::move(text);
    pendingDivider_ = divider;
}

void TerminalTab::start() {
    if (started_) {
        terminal_->setFocus(Qt::ShortcutFocusReason);
        return;
    }
    started_ = true;
    starting_ = true;
    QTimer::singleShot(0, this, [this] {
        starting_ = false;
        TerminalLaunch launch = launch_;
        // A file to run is typed at a shell's prompt, not into the profile's own command.
        if (!pendingCommandPath_.isEmpty())
            launch.command.clear();
        session_.setLaunch(launch);
        session_.restoreText(std::exchange(pendingText_, {}), pendingDivider_);
        terminal_->start(workingDirectory_);
        if (!session_.isRunning())
            pendingRunTexts_.clear();
    });
}

void TerminalTab::setProfile(const TerminalProfile& profile) {
    profileId_ = profile.id;
    launch_ = profile.launch;
    session_.setScrollbackLimit(profile.scrollbackLines);
    terminal_->setCursorStyle(profile.cursorShape, profile.cursorBlink);
}

bool TerminalTab::restart() {
    pendingCommandPath_.clear();
    pendingRun_.clear();
    pendingRunTexts_.clear();
    runTextSentAt_ = {};
    runQuiet_.stop();
    runDeadline_.stop();
    session_.setLaunch(launch_);
    return terminal_->restart();
}

void TerminalTab::stop() { session_.stop(); }

void TerminalTab::typeText(const QString& text) {
    // Typed, never run: a line break or another control character would run or edit it, since
    // a paste is only bracketed when the shell asks for it.
    QString typed;
    typed.reserve(text.size());
    for (const QChar character : text)
        if (character.unicode() >= 0x20 && character.unicode() != 0x7f &&
            character.category() != QChar::Other_Control)
            typed.append(character);
    if (session_.isRunning() && shellReady_) {
        session_.sendPaste(typed);
        return;
    }
    pendingTypedText_ = typed;
    if (session_.isRunning())
        typePendingTextWhenReady();
}

bool TerminalTab::runText(const QString& text) {
    if (!session_.isRunning() && !starting_)
        return false;
    if (session_.isRunning() && shellReady_) {
        sendRunText(text);
        return true;
    }
    pendingRunTexts_.append(text);
    if (session_.isRunning())
        typePendingTextWhenReady();
    return true;
}

void TerminalTab::sendRunText(const QString& text) {
    session_.sendPaste(text);
    session_.sendBytes(QByteArrayLiteral("\r"));
    runTextSentAt_ = QDateTime::currentDateTime();
}

bool TerminalTab::isAboutToRun() const {
    constexpr qint64 longestStartMs = 1000;
    return !pendingRunTexts_.isEmpty() ||
           (runTextSentAt_.isValid() &&
            runTextSentAt_.msecsTo(QDateTime::currentDateTime()) < longestStartMs);
}

void TerminalTab::typePendingTextWhenReady() {
    const auto waiting = [this] {
        return !shellReady_ && (!pendingTypedText_.isEmpty() || !pendingRunTexts_.isEmpty()) &&
               // A pending run command has its own readiness rules (runQuiet_, runDeadline_).
               pendingRun_.isEmpty();
    };
    if (!waiting())
        return;
    // A shell that prints nothing still gets the text, after at most three seconds.
    constexpr qint64 longestWaitMs = 3000;
    const qint64 left = longestWaitMs - (sinceStart_.isValid() ? sinceStart_.elapsed() : 0);
    QTimer::singleShot(qMax<qint64>(0, left), this, [this, waiting] {
        if (waiting())
            promptSettled_.start(0);
    });
}

void TerminalTab::applyTheme(const ThemePalette& palette) { terminal_->applyTheme(palette); }
void TerminalTab::applyColorScheme(const ColorScheme& scheme) {
    terminal_->applyColorScheme(scheme);
}

void TerminalTab::setTypography(const int fontSizePixels, const int lineHeightPixels,
                                const QString& fontFamily) {
    terminal_->setTypography(fontSizePixels, lineHeightPixels, fontFamily);
}

void TerminalTab::setTitleSettings(const TerminalTitleSettings& settings) {
    if (titleSettings_ == settings)
        return;
    titleSettings_ = settings;
    readRunningCommand();
    refreshTitle();
}

// From the shell's marks, so it needs shell integration and never asks the system. The text is
// program output and may hold a secret: it is only read for a title that shows it, and not kept.
void TerminalTab::readRunningCommand() {
    titleSource_.runningCommand.clear();
    if (titleSettings_.parts.testFlag(TerminalTitlePart::ActiveProcess) ||
        titleSettings_.parts.testFlag(TerminalTitlePart::Arguments)) {
        const QVector<TerminalCommand> commands = session_.commands();
        if (!commands.isEmpty() && commands.constLast().isRunning())
            titleSource_.runningCommand = commands.constLast().command;
    }
}

void TerminalTab::setProgramTitle(const QString& title) {
    titleSource_.programTitle = title;
    refreshTitle();
}

void TerminalTab::refreshTitle() {
    titleSource_.rows = session_.rows();
    titleSource_.columns = session_.columns();
    const QString title = terminalTitle(titleSettings_, titleSource_);
    if (title_ == title)
        return;
    title_ = title;
    emit titleChanged(title_);
}

QByteArray TerminalTab::commandForPath(const QString& path) {
    const QFileInfo file(path);
    const QString shell = session_.shellPath();
    const RunCommand command =
        runCommandFor(shellKindFor(shell), shell, file.absoluteFilePath(), file.isExecutable());
    if (!command.error.isEmpty()) {
        emit statusMessageRequested(command.error);
        return {};
    }
    return (command.line + QLatin1Char('\r')).toUtf8();
}

} // namespace faifocode
