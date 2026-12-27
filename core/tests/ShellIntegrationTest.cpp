#include "terminal/ShellIntegration.h"
#include "terminal/TerminalSession.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace faifocode;

namespace {

// The commands typed into each shell, live and in the recorded sessions under
// tests/fixtures/shell-sessions.
struct Step final {
    const char* typed;
    int exitCode;
    const char* output; // First row; nullptr when there is none
};
constexpr Step steps[] = {
    {"echo 'xin chào; 100%'", 0, "xin chào; 100%"},
    {"ls /no-such-folder 2>/dev/null; sh -c 'exit 3'", 3, nullptr},
    {"cd 'dự án'", 0, nullptr},
    {"printf 'one\\ntwo'", 0, "one"},
    {"printf '\\033[?1049h\\033]133;A\\007\\033]133;C\\007inner\\033[?1049l'", 0, nullptr},
    {"echo last", 0, "last"},
};

void writeFile(const QString& path, const QByteArray& text) {
    QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(text), text.size());
}

void verifySession(const TerminalSession& session, const QString& folder) {
    const QVector<TerminalCommand> commands = session.commands();
    QCOMPARE(commands.size(), static_cast<qsizetype>(std::size(steps)));
    for (qsizetype index = 0; index < commands.size(); ++index) {
        const TerminalCommand& command = commands.at(index);
        const Step& step = steps[index];
        QCOMPARE(command.command, QString::fromUtf8(step.typed));
        QVERIFY(command.commandIsExact);
        QCOMPARE(command.exitCode, std::optional(step.exitCode));
        QVERIFY(!command.isRunning());
        QVERIFY2(session.lineText(command.promptRow).contains(QStringLiteral("test> ")),
                 qPrintable(session.lineText(command.promptRow)));
        if (step.output != nullptr)
            QCOMPARE(session.lineText(command.outputRow), QString::fromUtf8(step.output));
        // The whole output and nothing else, though each shell ends a row without a line break in
        // its own way.
        const std::optional<TerminalCommandBlock> block = session.commandBlock(command.id);
        QVERIFY(block && block->command.outputIsComplete);
        const QString first = step.output == nullptr ? QString() : QString::fromUtf8(step.output);
        QCOMPARE(block->output,
                 first == QStringLiteral("one") ? QStringLiteral("one\ntwo") : first);
        if (index > 0)
            QVERIFY(command.promptRow >= commands.at(index - 1).outputEndRow - 1);
    }
    QCOMPARE(QFileInfo(session.currentDirectory()).fileName(), QStringLiteral("dự án"));
    if (!folder.isEmpty())
        QCOMPARE(QFileInfo(session.currentDirectory()).canonicalFilePath(),
                 QFileInfo(folder).canonicalFilePath());
}

// fish 4 names the machine in its own directory report, which a terminal on another machine
// refuses. The script replaces that report, so no report after the first prompt names a host.
void verifyReportsNameNoHost(const QByteArray& output) {
    const QByteArray report = "\x1b]7;file://";
    const qsizetype prompt = output.indexOf("\x1b]133;A");
    QVERIFY(prompt >= 0);
    qsizetype at = output.indexOf(report, prompt);
    QVERIFY(at >= 0);
    for (; at >= 0; at = output.indexOf(report, at + 1))
        QVERIFY2(output.mid(at + report.size(), 1) == "/",
                 output.mid(at, 80).toPercentEncoding("/:;").constData());
}

} // namespace

class ShellIntegrationTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void cleanup();
    void replaysRecordedSessions_data();
    void replaysRecordedSessions();
    void marksRealShells_data();
    void marksRealShells();
    void keepsTheUsersStartup_data();
    void keepsTheUsersStartup();
    void marksAShellThatRejectsUnsetVariables_data();
    void marksAShellThatRejectsUnsetVariables();
    void marksTheShellOfAProfile_data();
    void marksTheShellOfAProfile();
    void leavesOtherCommandsAlone_data();
    void leavesOtherCommandsAlone();
    void settingTurnsItOff();
    void repairsItsScripts();
    void leavesOtherShellsAlone();

  private:
    static QStringList shells();
    static QStringList missingShells();
    void addShells();
    // Starts the shell in home_ and waits for its first prompt.
    void startShell(TerminalSession& session, const QString& shell);

    std::unique_ptr<QTemporaryDir> home_; // New for each test: a shell that ends may still write
    QByteArray savedHome_;
    QByteArray savedShell_;
};

void ShellIntegrationTest::initTestCase() {
    QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodeTests"));
    QCoreApplication::setApplicationName(QStringLiteral("ShellIntegrationTest"));
    QStandardPaths::setTestModeEnabled(true);
    savedHome_ = qgetenv("HOME");
    savedShell_ = qgetenv("SHELL");
}

void ShellIntegrationTest::init() {
    QSettings().clear();
    home_ = std::make_unique<QTemporaryDir>(QStringLiteral("/tmp/faifocode-shell-XXXXXX"));
    QVERIFY(home_->isValid());
    const QString home = home_->path();
    QVERIFY(QDir().mkpath(home + QStringLiteral("/dự án")));
    writeFile(home + QStringLiteral("/.zshenv"), "ORDER=zshenv\n");
    writeFile(home + QStringLiteral("/.zprofile"), "ORDER+=,zprofile\n");
    writeFile(home + QStringLiteral("/.zshrc"), "ORDER+=,zshrc\nPS1='test> '\n");
    writeFile(home + QStringLiteral("/.zlogin"), "ORDER+=,zlogin\n");
    writeFile(home + QStringLiteral("/.bash_profile"),
              "ORDER=bash_profile\n[ -r ~/.bashrc ] && . ~/.bashrc\n");
    writeFile(home + QStringLiteral("/.bashrc"),
              "ORDER=$ORDER,bashrc\nPS1='test> '\nPROMPT_COMMAND='LAST=$?'\n");
    writeFile(home + QStringLiteral("/.config/fish/config.fish"),
              "set -g ORDER config\nset -g fish_greeting\n"
              "function fish_prompt\n    echo -n 'test> '\nend\n"
              "function fish_right_prompt\nend\n");
    qputenv("HOME", QFile::encodeName(home));
    qunsetenv("ZDOTDIR");
    qunsetenv("XDG_CONFIG_HOME");
    qunsetenv("XDG_DATA_HOME");
    qunsetenv("PROMPT_COMMAND");
    qputenv("LC_ALL", "en_US.UTF-8");
    // Ubuntu's /etc/zsh/zshrc runs compinit, which asks a question before the first prompt when a
    // completion folder of the machine is writable by others.
    qputenv("skip_global_compinit", "1");
}

void ShellIntegrationTest::cleanup() {
    qputenv("HOME", savedHome_);
    qputenv("SHELL", savedShell_);
    qunsetenv("ZDOTDIR");
}

void ShellIntegrationTest::replaysRecordedSessions_data() {
    QTest::addColumn<QString>("path");
    const QDir folder(QStringLiteral(FAIFOCODE_SHELL_SESSIONS));
    const QStringList names = folder.entryList({QStringLiteral("*.session")});
    QVERIFY(names.size() >= 5);
    for (const QString& name : names)
        QTest::newRow(qPrintable(name)) << folder.filePath(name);
}

void ShellIntegrationTest::replaysRecordedSessions() {
    QFETCH(QString, path);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray recorded = file.readAll();
    if (QFileInfo(path).fileName().startsWith(QLatin1String("fish-")))
        verifyReportsNameNoHost(recorded);
    // At once, and in pieces that cut through sequences and characters.
    for (const qsizetype size : {recorded.size(), qsizetype(1), qsizetype(7)}) {
        TerminalSession session;
        for (qsizetype at = 0; at < recorded.size(); at += size)
            session.feedOutput(recorded.mid(at, size));
        verifySession(session, {});
    }
}

QStringList ShellIntegrationTest::shells() {
    // FAIFOCODE_TEST_SHELLS adds shells that are not on PATH, separated by colons.
    QStringList shells =
        qEnvironmentVariable("FAIFOCODE_TEST_SHELLS").split(QLatin1Char(':'), Qt::SkipEmptyParts);
    for (const QString& name :
         {QStringLiteral("zsh"), QStringLiteral("bash"), QStringLiteral("fish")})
        if (const QString path = QStandardPaths::findExecutable(name); !path.isEmpty())
            shells.append(path);
    return shells;
}

QStringList ShellIntegrationTest::missingShells() {
    QStringList missing = {QStringLiteral("zsh"), QStringLiteral("bash"), QStringLiteral("fish")};
    for (const QString& shell : shells())
        missing.removeAll(QFileInfo(shell).fileName());
    return missing;
}

// A shell that is not installed has a row of its own, so that the log names it.
void ShellIntegrationTest::addShells() {
    QTest::addColumn<QString>("shell");
    for (const QString& shell : shells() + missingShells())
        QTest::newRow(qPrintable(shell)) << shell;
}

void ShellIntegrationTest::startShell(TerminalSession& session, const QString& shell) {
    qputenv("SHELL", QFile::encodeName(shell));
    QVERIFY(session.start(home_->path()));
    QTRY_VERIFY_WITH_TIMEOUT(
        session.lineText(session.historyLineCount() + session.cursorPosition().row, false)
            .startsWith(QStringLiteral("test> ")),
        20000);
}

void ShellIntegrationTest::marksRealShells_data() { addShells(); }

void ShellIntegrationTest::marksRealShells() {
    QFETCH(QString, shell);
    if (missingShells().contains(shell))
        QSKIP(qPrintable(shell + QStringLiteral(" is not installed")));
    TerminalSession session;
    QByteArray recorded;
    connect(&session, &TerminalSession::outputReceived, &session,
            [&recorded](const QByteArray& bytes) { recorded += bytes; });
    startShell(session, shell);
    qsizetype count = 0;
    for (const Step& step : steps) {
        // Let the line editor take over the terminal first.
        QTest::qWait(300);
        session.sendBytes(QByteArray(step.typed) + '\r');
        ++count;
        QTRY_VERIFY2_WITH_TIMEOUT(session.commands().size() == count &&
                                      !session.commands().constLast().isRunning(),
                                  recorded.toPercentEncoding(" ;'\r\n").constData(), 10000);
    }
    QTest::qWait(300);
    verifySession(session, home_->path() + QStringLiteral("/dự án"));
    if (QFileInfo(shell).fileName() == QLatin1String("fish"))
        verifyReportsNameNoHost(recorded);

    // Records a session for tests/fixtures/shell-sessions; see the README there.
    if (const QString folder = qEnvironmentVariable("FAIFOCODE_RECORD_SHELL_SESSIONS");
        !folder.isEmpty()) {
        recorded.replace(QFile::encodeName(home_->path()), "/tmp/faifocode-shell");
        recorded.replace(QFile::encodeName(QFileInfo(home_->path()).fileName()), "faifocode-shell");
        recorded.replace("file://" + QSysInfo::machineHostName().toUtf8(), "file://localhost");
        QString name = shell;
        writeFile(folder + QLatin1Char('/') + name.replace(QLatin1Char('/'), QLatin1Char('_')),
                  recorded);
    }
}

void ShellIntegrationTest::keepsTheUsersStartup_data() { addShells(); }

void ShellIntegrationTest::keepsTheUsersStartup() {
    QFETCH(QString, shell);
    if (missingShells().contains(shell))
        QSKIP(qPrintable(shell + QStringLiteral(" is not installed")));
    const QString name = QFileInfo(shell).fileName();
    const auto snapshot = [this] {
        QStringList files;
        for (const QFileInfo& file :
             QDir(home_->path()).entryInfoList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot)) {
            QFile content(file.absoluteFilePath());
            if (file.fileName().contains(QLatin1String("history")) ||
                file.fileName().startsWith(QLatin1String(".zcompdump")) ||
                !content.open(QIODevice::ReadOnly))
                continue;
            files.append(file.fileName() + QString::fromUtf8(content.readAll()));
        }
        return files;
    };
    const QStringList before = snapshot();
    TerminalSession session;
    startShell(session, shell);
    QTest::qWait(300);
    // zsh reads $NAME:e as a modifier, and fish has no braces here.
    session.sendBytes(name == QLatin1String("fish")
                          ? "echo \"order:$ORDER:$ZDOTDIR$FAIFOCODE_ZDOTDIR:end\"\r"
                          : "echo \"order:${ORDER}:${ZDOTDIR}${FAIFOCODE_ZDOTDIR}:end\"\r");
    const QString order = name == QLatin1String("zsh")
                              ? QStringLiteral("zshenv,zprofile,zshrc,zlogin")
                          : name == QLatin1String("bash") ? QStringLiteral("bash_profile,bashrc")
                                                          : QStringLiteral("config");
    const auto shows = [&session](const QString& text) {
        for (int row = 0; row < session.contentLineCount(); ++row)
            if (session.lineText(row) == text)
                return true;
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(shows(QStringLiteral("order:%1::end").arg(order)), 10000);

    if (name == QLatin1String("bash")) {
        // The user's PROMPT_COMMAND still sees the exit code, and so does the next command.
        session.sendBytes("sh -c 'exit 7'\r");
        QTRY_COMPARE_WITH_TIMEOUT(session.commands().size(), 2, 10000);
        QTest::qWait(300);
        session.sendBytes("echo \"code:$?:$LAST\"\r");
        QTRY_VERIFY_WITH_TIMEOUT(shows(QStringLiteral("code:7:7")), 10000);
    }
    if (name == QLatin1String("zsh")) {
        // A ZDOTDIR of the user's own.
        const QString folder = home_->path() + QStringLiteral("/zsh files");
        writeFile(folder + QStringLiteral("/.zshrc"), "ORDER=own\nPS1='test> '\n");
        qputenv("ZDOTDIR", QFile::encodeName(folder));
        TerminalSession second;
        startShell(second, shell);
        QTest::qWait(300);
        second.sendBytes("[[ $ZDOTDIR == */'zsh files' ]] && echo \"own:$ORDER\"\r");
        QTRY_COMPARE_WITH_TIMEOUT(second.commands().size(), 1, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!second.commands().constFirst().isRunning(), 10000);
        QCOMPARE(second.lineText(second.commands().constFirst().outputRow),
                 QStringLiteral("own:own"));
    }
    session.stop();
    QCOMPARE(snapshot(), before);
}

void ShellIntegrationTest::marksAShellThatRejectsUnsetVariables_data() { addShells(); }

// set -u in a startup file: bash before 4.4 takes the DEBUG trap, later ones PS0.
void ShellIntegrationTest::marksAShellThatRejectsUnsetVariables() {
    QFETCH(QString, shell);
    if (missingShells().contains(shell))
        QSKIP(qPrintable(shell + QStringLiteral(" is not installed")));
    if (QFileInfo(shell).fileName() == QLatin1String("fish"))
        QSKIP("fish has no such option");
    writeFile(home_->path() + QStringLiteral("/.zshrc"), "setopt no_unset\nPS1='test> '\n");
    writeFile(home_->path() + QStringLiteral("/.bash_profile"), "set -u\nPS1='test> '\n");
    TerminalSession session;
    QByteArray recorded;
    connect(&session, &TerminalSession::outputReceived, &session,
            [&recorded](const QByteArray& bytes) { recorded += bytes; });
    startShell(session, shell);
    const QStringList typed = {QStringLiteral("echo \"options:$-\""), QStringLiteral("echo two")};
    for (qsizetype index = 0; index < typed.size(); ++index) {
        QTest::qWait(300);
        session.sendBytes(typed.at(index).toUtf8() + '\r');
        QTRY_VERIFY2_WITH_TIMEOUT(session.commands().size() == index + 1 &&
                                      !session.commands().constLast().isRunning(),
                                  recorded.toPercentEncoding(" ;'\r\n").constData(), 10000);
        const TerminalCommand command = session.commands().constLast();
        QCOMPARE(command.command, typed.at(index));
        QVERIFY(command.commandIsExact);
        QCOMPARE(command.exitCode, std::optional(0));
    }
    const QString options = session.lineText(session.commands().constFirst().outputRow);
    QVERIFY2(options.startsWith(QStringLiteral("options:")) &&
                 options.sliced(8).contains(QLatin1Char('u')),
             qPrintable(options));
    QCOMPARE(session.lineText(session.commands().constLast().outputRow), QStringLiteral("two"));
    // What bash and zsh say about an unset variable.
    QVERIFY2(!recorded.contains("unbound variable") && !recorded.contains("parameter not set"),
             recorded.toPercentEncoding(" ;'\r\n").constData());
    session.stop();
}

void ShellIntegrationTest::marksTheShellOfAProfile_data() {
    QTest::addColumn<QString>("loginShell");
    QTest::addColumn<QString>("command");
    const QStringList all = shells();
    for (const QString& loginShell : all) {
        QTest::addRow("%s alone", qPrintable(loginShell)) << loginShell << QString();
        for (const QString& shell : all)
            for (const QString& options : {QString(), QStringLiteral(" -l")})
                QTest::addRow("%s runs %s%s", qPrintable(loginShell), qPrintable(shell),
                              qPrintable(options))
                    << loginShell << shell + options;
    }
    for (const QString& shell : missingShells())
        QTest::newRow(qPrintable(shell)) << shell << QString();
}

void ShellIntegrationTest::marksTheShellOfAProfile() {
    QFETCH(QString, loginShell);
    QFETCH(QString, command);
    if (missingShells().contains(loginShell))
        QSKIP(qPrintable(loginShell + QStringLiteral(" is not installed")));
    const bool login = command.isEmpty() || command.endsWith(QLatin1String(" -l"));
    const QString name =
        QFileInfo(command.isEmpty() ? loginShell : command.section(QLatin1Char(' '), 0, 0))
            .fileName();
    // zsh takes its files from the ZDOTDIR of the profile.
    const QString folder = home_->path() + QStringLiteral("/zsh files");
    writeFile(folder + QStringLiteral("/.zshrc"), "ORDER=own\nPS1='test> '\n");
    TerminalSession session;
    session.setLaunch(
        {command, {QStringLiteral("KP_VALUE=a=b c"), QStringLiteral("ZDOTDIR=") + folder}});
    startShell(session, loginShell);
    QTest::qWait(300);
    session.sendBytes("echo \"$ORDER,$KP_VALUE,$ZDOTDIR,$FAIFOCODE_ZDOTDIR$FAIFOCODE_BASHRC\"\r");
    QTRY_VERIFY_WITH_TIMEOUT(
        session.commands().size() == 1 && !session.commands().constFirst().isRunning(), 10000);
    const TerminalCommand echoed = session.commands().constFirst();
    QVERIFY(echoed.commandIsExact);
    QVERIFY(echoed.command.startsWith(QStringLiteral("echo ")));
    QString output;
    for (int row = echoed.outputRow; row < echoed.outputEndRow; ++row)
        output += session.lineText(row);
    const QString order = name == QLatin1String("zsh")    ? QStringLiteral("own")
                          : name == QLatin1String("fish") ? QStringLiteral("config")
                          : login                         ? QStringLiteral("bash_profile,bashrc")
                                                          : QStringLiteral(",bashrc");
    QCOMPARE(output, QStringLiteral("%1,a=b c,%2,").arg(order, folder));
    QCOMPARE(QFileInfo(session.currentDirectory()).canonicalFilePath(),
             QFileInfo(home_->path()).canonicalFilePath());
}

void ShellIntegrationTest::leavesOtherCommandsAlone_data() {
    QTest::addColumn<QString>("command");
    for (const char* command : {"echo hi", "fish -c ls", "zsh script.zsh", "zsh; ls", "bash --norc",
                                "$HOME/bin/zsh", "my zsh", "exec bash", "tmux", "ssh host"})
        QTest::newRow(command) << QString::fromLatin1(command);
}

void ShellIntegrationTest::leavesOtherCommandsAlone() {
    QFETCH(QString, command);
    for (const char* name : {"zsh", "bash", "fish", "tcsh"}) {
        const ShellStart start = shellStartFor(QStringLiteral("/bin/") + QLatin1String(name),
                                               {command, {QStringLiteral("KP_VALUE=1")}}, true);
        QCOMPARE(start.arguments,
                 (QByteArrayList{QByteArray("-") + name, "-i", "-c", command.toLatin1()}));
        QCOMPARE(start.environment.size(), std::size_t(1));
    }
}

void ShellIntegrationTest::settingTurnsItOff() {
    QVERIFY(shellIntegrationEnabled());
    QSettings().setValue(QStringLiteral("terminal/shellIntegration"), false);
    QVERIFY(!shellIntegrationEnabled());
    const QString shell = QStandardPaths::findExecutable(QStringLiteral("bash"));
    if (shell.isEmpty())
        QSKIP("bash is not installed");
    TerminalSession session;
    startShell(session, shell);
    session.sendBytes("echo plain\r");
    QTRY_COMPARE_WITH_TIMEOUT(session.lineText(session.cursorPosition().row - 1),
                              QStringLiteral("plain"), 10000);
    QCOMPARE(session.commands().size(), 0);
    QCOMPARE(session.currentDirectory(), home_->path());
}

void ShellIntegrationTest::repairsItsScripts() {
    const ShellStart start = shellStartFor(QStringLiteral("/bin/bash"), {}, true);
    QCOMPARE(start.arguments.size(), 4);
    QVERIFY(start.integrated);
    const QString script = QFile::decodeName(start.arguments.at(2));
    QFile file(script);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray content = file.readAll();
    file.close();
    QCOMPARE(QFileInfo(QFileInfo(script).absolutePath()).permissions() &
                 (QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ReadOther |
                  QFileDevice::WriteOther),
             QFileDevice::Permissions());
    writeFile(script, "echo changed\n");
    QCOMPARE(shellStartFor(QStringLiteral("/bin/bash"), {}, true).arguments, start.arguments);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), content);
}

void ShellIntegrationTest::leavesOtherShellsAlone() {
    for (const QString& shell : {QStringLiteral("/bin/sh"), QStringLiteral("/bin/dash"),
                                 QStringLiteral("/opt/bash-like")}) {
        const ShellStart start = shellStartFor(shell, {}, true);
        QCOMPARE(start.arguments,
                 (QByteArrayList{"-" + QFileInfo(shell).fileName().toLocal8Bit(), "-i"}));
        QVERIFY(start.environment.empty());
        QVERIFY(!start.integrated);
    }
    // The caller says which ZDOTDIR is the user's; this process may have another one.
    const ShellStart zsh = shellStartFor(QStringLiteral("/bin/zsh"), {}, true, "/home/me/zsh");
    QVERIFY(zsh.integrated);
    QCOMPARE(zsh.environment.front(),
             (std::pair<QByteArray, QByteArray>{"FAIFOCODE_ZDOTDIR", "/home/me/zsh"}));
    QCOMPARE(shellStartFor(QStringLiteral("/bin/zsh"), {}, false).arguments,
             (QByteArrayList{"-zsh", "-i"}));
    // A login shell whose syntax we do not know gets the command as it is.
    QCOMPARE(
        shellStartFor(QStringLiteral("/bin/tcsh"), {QStringLiteral("zsh"), {}}, true).arguments,
        (QByteArrayList{"-tcsh", "-i", "-c", "zsh"}));
    QCOMPARE(
        shellStartFor(QStringLiteral("/bin/zsh"), {QStringLiteral("fish"), {}}, false).arguments,
        (QByteArrayList{"-zsh", "-i", "-c", "fish"}));
}

QTEST_GUILESS_MAIN(ShellIntegrationTest)
#include "ShellIntegrationTest.moc"
