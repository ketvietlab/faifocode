#include "DaemonClient.h"
#include "FaifoAppearance.h"
#include "SidebarDestinations.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "agent/DaemonTranscriptProjection.h"
#include "agent/FileReveal.h"
#include "agent/TranscriptFileLocation.h"
#include "app/MainWindow.h"
#include "app/TranscriptFileType.h"
#include "editor/EditorWidget.h"
#include "terminal/TerminalView.h"
#include "ui/Theme.h"

#include "daemon/FakeCodex.h"

#include <QAbstractButton>
#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QApplication>
#include <QDesktopServices>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QMessageBox>
#include <QProcess>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickTextDocument>
#include <QQuickView>
#include <QScopeGuard>
#include <QSettings>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QTimer>
#include <QUrl>
#include <QtTest>

#include <algorithm>
#include <memory>

namespace {
// The daemon writes its token before it opens the journal and listens, which takes seconds
// on a busy machine, so the token file does not say the endpoint is up. A client made before
// then only retries, each time after a longer delay.
bool daemonListens(const QString& socket) {
    QLocalSocket probe;
    probe.connectToServer(socket);
    return probe.waitForConnected(100);
}
} // namespace

class TranscriptFileOpeningTest final : public QObject {
    Q_OBJECT

  public slots:
    void recordOpen(const QUrl& url) { opened_.append(url); }

  private slots:
    void initTestCase() {
        QVERIFY(settings_.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
        qputenv("FAIFOCODE_DAEMON_SOCKET", settings_.filePath("isolated.sock").toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", settings_.filePath("isolated-token").toUtf8());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                settings_.filePath("worktrees.sqlite").toUtf8());
    }

    void cleanup() {
        QDesktopServices::unsetUrlHandler("file");
        QDesktopServices::unsetUrlHandler("smb");
        QDesktopServices::unsetUrlHandler("zoommtg");
        faifocode::file_reveal::setHandler({});
    }
    void opensTerminalLinksInTheEditor() {
        QTemporaryDir directory;
        const QString path =
            QFileInfo(directory.path()).canonicalFilePath() + QStringLiteral("/báo cáo.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write("one\ntwo\nthree\nfour\n") > 0);
        file.close();
        opened_.clear();
        QDesktopServices::setUrlHandler("file", this, "recordOpen");
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(directory.path());
        window.show();
        const auto currentLine = [&window, &path] {
            for (const auto* editor : window.findChildren<faifocode::EditorWidget*>())
                if (editor->document().filePath() == path)
                    return editor->currentLine();
            return 0;
        };
        QAction* toggle = nullptr;
        for (auto* action : window.findChildren<QAction*>())
            if (action->isCheckable() && action->text().remove('&') == "Terminal")
                toggle = action;
        QVERIFY(toggle);
        toggle->setChecked(true);
        auto* view = window.findChild<faifocode::TerminalView*>();
        QVERIFY(view);
        emit view->fileLinkActivated(path, 3, 1);
        QTRY_COMPARE(currentLine(), 3);

        // The Agent Workspace has terminals of its own.
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        toggle->setChecked(false);
        toggle->setChecked(true);
        auto views = window.findChildren<faifocode::TerminalView*>();
        views.removeOne(view);
        QVERIFY(!views.isEmpty());
        emit views.constLast()->fileLinkActivated(path, 2, 0);
        QTRY_COMPARE(currentLine(), 2);
        QVERIFY(opened_.isEmpty());
    }
    void choosesLinkActions() {
        using faifocode::TranscriptFileAction;
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QDir root(directory.path());
        const auto write = [&root](const QString& name, const QByteArray& bytes,
                                   bool executable = false) {
            QFile file(root.filePath(name));
            if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
                return false;
            file.close();
            return !executable || file.setPermissions(file.permissions() | QFileDevice::ExeOwner);
        };
        QVERIFY(write("image.png", QByteArray::fromHex("89504e470d0a1a0a0000")));
        QVERIFY(write("report.pdf", "%PDF-1.7\n"));
        QVERIFY(write("clip.mp4", QByteArray::fromHex("000000186674797069736f6d")));
        QVERIFY(write("run.sh", "#!/bin/sh\necho hello\n", true));
        QVERIFY(write("report", QByteArray::fromHex("cffaedfe07000001"), true));
        QVERIFY(write("tool.jar", QByteArray::fromHex("504b0304000000")));
        QVERIFY(write("Shell.terminal", QByteArray("bplist00\x01\x02", 10)));
        QVERIFY(root.mkpath("Example.app/Contents"));
        QVERIFY(root.mkpath("folder"));

        const auto action = [&root](const QString& name) {
            return faifocode::transcriptFileAction(root.filePath(name));
        };
        QCOMPARE(action("image.png"), TranscriptFileAction::View);
        QCOMPARE(action("report.pdf"), TranscriptFileAction::View);
        QCOMPARE(action("clip.mp4"), TranscriptFileAction::View);
        // A script opens as text; nothing runs.
        QCOMPARE(action("run.sh"), TranscriptFileAction::Edit);
        for (const QString& name : {QStringLiteral("report"), QStringLiteral("tool.jar"),
                                    QStringLiteral("Shell.terminal"), QStringLiteral("Example.app"),
                                    QStringLiteral("folder")})
            QVERIFY2(action(name) == TranscriptFileAction::Reveal, qPrintable(name));
        QCOMPARE(action("missing.png"), TranscriptFileAction::Missing);

        using faifocode::TranscriptUrlAction;
        QCOMPARE(faifocode::transcriptUrlAction(QUrl("https://example.com")),
                 TranscriptUrlAction::Open);
        QCOMPARE(faifocode::transcriptUrlAction(QUrl("mailto:team@example.com")),
                 TranscriptUrlAction::Open);
        for (const char* link : {"smb://attacker.example/share", "ssh://host", "zoommtg:join",
                                 "ms-msdt:/id", "vscode://file/x"})
            QVERIFY2(faifocode::transcriptUrlAction(QUrl(link)) == TranscriptUrlAction::Confirm,
                     link);
        QCOMPARE(faifocode::transcriptUrlAction(QUrl("file://attacker.example/share/x")),
                 TranscriptUrlAction::Refuse);
        QVERIFY(faifocode::isRemoteFileLink("//attacker.example/share/x"));
        QVERIFY(faifocode::isRemoteFileLink("\\\\attacker.example\\share"));
        QVERIFY(faifocode::isRemoteFileLink("file://attacker.example/share/x"));
        QVERIFY(!faifocode::isRemoteFileLink("file:///tmp/x"));
        QVERIFY(!faifocode::isRemoteFileLink("file://localhost/tmp/x"));
        QVERIFY(!faifocode::isRemoteFileLink("/tmp/x"));
    }

    void classifiesFiles_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QByteArray>("contents");
        QTest::addColumn<bool>("text");
        QTest::newRow("source") << QStringLiteral("main.cpp")
                                << QByteArray("int main() { return 0; }\n") << true;
        QTest::newRow("typescript") << QStringLiteral("main.ts")
                                    << QByteArray("export const answer: number = 42;\n") << true;
        QTest::newRow("javascript-module")
            << QStringLiteral("brand.mjs") << QByteArray("export const brand = 'FaifoCode';\n")
            << true;
        QTest::newRow("json") << QStringLiteral("config.json") << QByteArray("{\"enabled\":true}\n")
                              << true;
        QTest::newRow("xml") << QStringLiteral("config.xml")
                             << QByteArray("<?xml version=\"1.0\"?><root/>") << true;
        QTest::newRow("unicode") << QStringLiteral("notes.md")
                                 << QStringLiteral("Tiếng Việt 😌\n").toUtf8() << true;
        QTest::newRow("extensionless")
            << QStringLiteral("README") << QByteArray("Project notes\n") << true;
        QTest::newRow("unknown-text")
            << QStringLiteral("source.custom") << QByteArray("custom source\n") << true;
        QTest::newRow("empty") << QStringLiteral("new.txt") << QByteArray() << true;
        QTest::newRow("utf16") << QStringLiteral("notes.txt")
                               << QByteArray::fromHex("fffe680069000a00") << true;
        QTest::newRow("script") << QStringLiteral("run.sh") << QByteArray("#!/bin/sh\necho hello\n")
                                << true;
        QTest::newRow("png") << QStringLiteral("image.png")
                             << QByteArray::fromHex("89504e470d0a1a0a0000") << false;
        QTest::newRow("svg") << QStringLiteral("vector.svg")
                             << QByteArray("<svg xmlns=\"http://www.w3.org/2000/svg\"/>") << false;
        QTest::newRow("pdf") << QStringLiteral("report.pdf") << QByteArray("%PDF-1.7\n") << false;
        QTest::newRow("zip") << QStringLiteral("archive.zip")
                             << QByteArray::fromHex("504b0304000000") << false;
        QTest::newRow("office") << QStringLiteral("report.docx")
                                << QByteArray::fromHex("504b0304000000") << false;
        QTest::newRow("binary-txt")
            << QStringLiteral("wrong.txt") << QByteArray::fromHex("00010203ff") << false;
        QTest::newRow("pdf-txt") << QStringLiteral("wrong.txt") << QByteArray("%PDF-1.7\n")
                                 << false;
        QTest::newRow("no-extension-binary")
            << QStringLiteral("binary") << QByteArray::fromHex("cffaedfe00000000") << false;
        QTest::newRow("empty-pdf") << QStringLiteral("empty.pdf") << QByteArray() << false;
    }

    void classifiesFiles() {
        QFETCH(QString, name);
        QFETCH(QByteArray, contents);
        QFETCH(bool, text);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath(name);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(contents), contents.size());
        file.close();
        QCOMPARE(faifocode::isTranscriptTextFile(path), text);
    }

    void routesTranscriptLinks() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QDir root(QFileInfo(directory.path()).canonicalFilePath());
        const auto write = [&root](const QString& name, const QByteArray& bytes) {
            QFile file(root.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        QVERIFY(write("notes.txt", "one\ntwo\nthree\n"));
        QVERIFY(write("ảnh #1.png", QByteArray::fromHex("89504e470d0a1a0a0000")));
        QVERIFY(write("report.pdf", "%PDF-1.7\n"));
        QVERIFY(root.mkpath("Example.app/Contents"));
#if !defined(Q_OS_WIN) // QFile::link makes a .lnk shortcut on Windows, not a symbolic link
        QVERIFY(QFile::link(root.filePath("ảnh #1.png"), root.filePath("image-link")));
#endif
        QVERIFY(write("report", QByteArray::fromHex("cffaedfe07000001")));
        QVERIFY(QFile(root.filePath("report"))
                    .setPermissions(QFile(root.filePath("report")).permissions() |
                                    QFileDevice::ExeOwner));
        QTemporaryDir outside;
        QVERIFY(outside.isValid());
        const QString outsideImage =
            QDir(QFileInfo(outside.path()).canonicalFilePath()).filePath("elsewhere.png");
        {
            QFile file(outsideImage);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QByteArray::fromHex("89504e470d0a1a0a0000"));
        }

        // Intercept the OS handoff: tests must never launch a viewer or executable.
        opened_.clear();
        QDesktopServices::setUrlHandler("file", this, "recordOpen");
        QDesktopServices::setUrlHandler("smb", this, "recordOpen");
        QDesktopServices::setUrlHandler("zoommtg", this, "recordOpen");
        QStringList revealed;
        faifocode::file_reveal::setHandler(
            [&revealed](const QString& path) { revealed.append(path); });
        // Answers the next confirmation the window asks.
        const auto answerNextQuestion = [](QMessageBox::StandardButton button) {
            QTimer::singleShot(0, [button] {
                if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                    box->button(button)->click();
            });
        };
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.resize(1100, 700);
        window.openFolder(directory.path());
        window.show();
        for (auto* action : window.findChildren<QAction*>()) {
            if (action->text() == "Agent Workspace")
                action->setChecked(true);
        }
        auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
        QVERIFY(agent);
        agent->openRelativeFile(root.filePath("notes.txt") + ":2");
        faifocode::EditorWidget* textEditor = nullptr;
        for (auto* editor : window.findChildren<faifocode::EditorWidget*>()) {
            if (editor->document().filePath() == root.filePath("notes.txt"))
                textEditor = editor;
        }
        QVERIFY(textEditor);
        QCOMPARE(textEditor->currentLine(), 2);
        QCOMPARE(opened_.size(), 0);
        const auto editorCount = window.findChildren<faifocode::EditorWidget*>().size();

#if defined(Q_OS_WIN)
        const QStringList names{"ảnh #1.png", "report.pdf"};
#else
        const QStringList names{"ảnh #1.png", "report.pdf", "image-link"};
#endif
        for (const auto& name : names) {
            const QString path = root.filePath(name);
            agent->openRelativeFile(QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded));
            QCOMPARE(opened_.last().toLocalFile(), QFileInfo(path).canonicalFilePath());
            QCOMPARE(window.findChildren<faifocode::EditorWidget*>().size(), editorCount);
            QCOMPARE(textEditor->currentLine(), 2);
        }
        QCOMPARE(opened_.size(), names.size());
        // An app bundle and an executable are revealed, not launched.
        for (const QString& name : {QStringLiteral("Example.app"), QStringLiteral("report")}) {
            agent->openRelativeFile(QUrl::fromLocalFile(root.filePath(name)).toString());
            QCOMPARE(revealed.last(), QFileInfo(root.filePath(name)).canonicalFilePath());
        }
        QCOMPARE(opened_.size(), names.size());
        agent->openRelativeFile(root.filePath("missing.png"));
        QCOMPARE(opened_.size(), names.size());
        QVERIFY(window.statusBar()->currentMessage().startsWith("File not found:"));

        // A file outside the worktree opens like any other file the user can read.
        agent->openRelativeFile(outsideImage);
        QCOMPARE(opened_.size(), names.size() + 1);
        QCOMPARE(opened_.last().toLocalFile(), outsideImage);

        // Other schemes ask with the full URL; a network file location is refused outright.
        answerNextQuestion(QMessageBox::Cancel);
        agent->openRelativeFile("smb://attacker.example/share");
        answerNextQuestion(QMessageBox::Cancel);
        agent->openRelativeFile("zoommtg:join?confno=1");
        QCOMPARE(opened_.size(), names.size() + 1);
        answerNextQuestion(QMessageBox::Open);
        agent->openRelativeFile("zoommtg:join?confno=1");
        QCOMPARE(opened_.last().scheme(), QStringLiteral("zoommtg"));
        const qsizetype before = opened_.size();
        for (const QString& link : {QStringLiteral("file://attacker.example/share/x.png"),
                                    QStringLiteral("//attacker.example/share/x.png")}) {
            agent->openRelativeFile(link);
            QCOMPARE(opened_.size(), before);
            QVERIFY(window.statusBar()->currentMessage().startsWith("Refused a link"));
        }
        QCOMPARE(revealed.size(), 2);

        // The boundary is the checkout the agent ran in, not the conversation's path.
        agent->setActivePath(root.path());
        QVERIFY(write("plan.md", "plan\nreview\n"));
        agent->openRelativeFile("plan.md:2");
        const auto editors = window.findChildren<faifocode::EditorWidget*>();
        const auto planOpened =
            std::any_of(editors.cbegin(), editors.cend(), [&root](const auto* editor) {
                return editor->document().filePath() == root.filePath("plan.md");
            });
        QVERIFY(planOpened);
        for (const auto& name : {"Notes #1.md", "100%20.md", "100 .md"}) {
            QFile file(root.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("line one\nline two\n"), 18);
        }
        for (const auto& name : {"Notes #1.md", "100%20.md"}) {
            const auto path = root.filePath(name);
            agent->openRelativeFile(faifocode::agent_message::fileLocation(path, 2, {}, {}));
            auto* tabs = window.findChild<QTabWidget*>("agentDetailTabs");
            QVERIFY(tabs);
            auto* editor = qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
            QVERIFY(editor);
            QCOMPARE(editor->document().filePath(), QFileInfo(path).canonicalFilePath());
            QCOMPARE(editor->currentLine(), 2);
        }
        agent->setExecutionBranch("linked", QFileInfo(outside.path()).canonicalFilePath(), 2);
        QSignalSpy refused(agent, &faifocode::AgentWorkspaceView::composerErrorOccurred);
        agent->openRelativeFile("plan.md:2");
        agent->openRelativeFile("notes.txt:3");
        QCOMPARE(refused.size(), 2);
        QCOMPARE(textEditor->currentLine(), 2);
        const qsizetype beforeLinked = opened_.size();
        agent->openRelativeFile(outsideImage);
        QCOMPARE(opened_.size(), beforeLinked + 1);
        // The former checkout's image is now outside the worktree, and still opens.
        agent->openRelativeFile(QUrl::fromLocalFile(root.filePath("ảnh #1.png")).toString());
        QCOMPARE(opened_.size(), beforeLinked + 2);
    }

    // "Open resource" takes files and web pages, not other schemes. A Windows drive letter is
    // not a scheme.
    void activityResourceTellsAPathFromAScheme_data() {
        QTest::addColumn<QString>("target");
        QTest::addColumn<bool>("opens");
        QTest::newRow("windows-slashes") << "C:/work/100 .md" << true;
        QTest::newRow("windows-backslashes") << R"(c:\work\notes.md)" << true;
        QTest::newRow("posix") << "/work/notes.md" << true;
        QTest::newRow("relative") << "docs/notes.md" << true;
        QTest::newRow("file-url") << "file:///work/notes.md" << true;
        QTest::newRow("web") << "https://example.com/notes" << true;
        QTest::newRow("mail") << "mailto:someone@example.com" << false;
        QTest::newRow("data") << "data:text/plain,hi" << false;
        QTest::newRow("one-letter-url") << "x://host/notes" << false;
    }
    void activityResourceTellsAPathFromAScheme() {
        QFETCH(QString, target);
        QFETCH(bool, opens);
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData(R"(import QtQml
import "qrc:/agent/TranscriptRenderers.js" as Renderers
QtObject {
    property string target
    readonly property string resource:
        Renderers.resource({target: target, subtype: "fileRead", payload: ({})})
})",
                          QUrl());
        const std::unique_ptr<QObject> object(
            component.createWithInitialProperties({{"target", target}}));
        QVERIFY2(object, qPrintable(component.errorString()));
        QCOMPARE(object->property("resource").toString(), opens ? target : QString());
    }

    void outsideLinksOpenWithoutEvidence() {
#if defined(Q_OS_WIN) && !defined(FAIFOCODE_SCRIPT_LAUNCHER)
        QSKIP("The fake provider requires the Python script launcher.");
#endif
        QTemporaryDir directory(QDir::temp().filePath("kp-link-XXXXXX"));
        QVERIFY(directory.isValid());
        const auto worktree = directory.filePath("worktree");
        QVERIFY(QDir().mkpath(worktree));
        const auto git = [](const QString& cwd, const QStringList& args) {
            QProcess process;
            process.setWorkingDirectory(cwd);
            process.start("git", args);
            return process.waitForFinished(5000) && process.exitCode() == 0;
        };
        const auto linked = directory.filePath("linked");
        QVERIFY(git(worktree, {"init", "-b", "main"}));
        QVERIFY(git(worktree, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.test",
                               "commit", "--allow-empty", "-m", "Fixture"}));
        QVERIFY(git(worktree, {"worktree", "add", "-b", "linked-branch", linked}));
        const QString planName = QStringLiteral("Kế hoạch #1.md");
        const QString fileName = "example.txt";
        const QString parenName = "guide(v2).txt";
        const QStringList resourceNames{"100 .md", "README.md", "100%20.md", planName};
        const auto parenPath = QDir(worktree).filePath(parenName);
        const auto planPath = QDir(worktree).filePath(planName);
        const auto sourcePath = QDir(worktree).filePath(fileName);
        for (const auto& root : {worktree, linked}) {
            for (const auto& name : resourceNames + QStringList{fileName, parenName}) {
                QFile file(QDir(root).filePath(name));
                QVERIFY(file.open(QIODevice::WriteOnly));
                const auto content = root == worktree ? QByteArray("source\nsecond\nthird\n")
                                                      : QByteArray("same name, wrong checkout\n");
                QCOMPARE(file.write(content), content.size());
            }
        }
        const auto planLink = QUrl::fromLocalFile(planPath).toString(QUrl::FullyEncoded) + ":2";
        const auto absoluteLink = QUrl::fromLocalFile(sourcePath).path(QUrl::FullyEncoded) + ":3";
        const auto notesPath = directory.filePath("notes.md");
        const auto reportPath = directory.filePath("report.pdf");
        const auto imagePath = directory.filePath("chart.png");
        const auto unverifiedPath = directory.filePath("unverified.pdf");
        const QByteArray notes = "one\ntwo\nthree\n";
        const QByteArray report = "%PDF-1.7\n";
        const QByteArray image = QByteArray::fromHex("89504e470d0a1a0a0000");
        for (const auto& [path, content] :
             {std::pair{notesPath, notes}, std::pair{reportPath, report},
              std::pair{imagePath, image}, std::pair{unverifiedPath, report}}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(content), content.size());
        }
        const auto fakeProvider = directory.filePath(fixtureName("fake-codex"));
        QVERIFY(writeFakeCodex(fakeProvider, directory.filePath("provider.log")));
        QJsonArray recordedFiles;
        for (const auto& path : {notesPath, reportPath, imagePath})
            recordedFiles.append(QFileInfo(path).canonicalFilePath());
        const auto socket = directory.filePath("ipc.sock");
        const auto token = directory.filePath("ipc.token");
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_DAEMON_DATA_DIR", directory.path());
        environment.insert(
            "FAIFOCODE_FAKE_CODEX_FILE_READS",
            QString::fromUtf8(QJsonDocument(recordedFiles).toJson(QJsonDocument::Compact)));
        environment.insert("FAIFOCODE_FAKE_CODEX_CHANGED_FILE", planPath);
        QJsonArray resourceFiles;
        for (const auto& name : resourceNames)
            resourceFiles.append(QDir(worktree).filePath(name));
        environment.insert(
            "FAIFOCODE_FAKE_CODEX_RESOURCE_READS",
            QString::fromUtf8(QJsonDocument(resourceFiles).toJson(QJsonDocument::Compact)));
        environment.insert("FAIFOCODE_FAKE_CODEX_LINKS",
                           QStringLiteral("[Plan](<%1>) [Relative file][notes] "
                                          "[Absolute file](<%2>) [Parentheses](guide(v2).txt) "
                                          "[Missing](missing.md)\n\n"
                                          "[notes]: ./example.txt:2 \"Reference title\"")
                               .arg(planLink, absoluteLink));
        QProcess daemon;
        daemon.setProcessEnvironment(environment);
        const auto startDaemon = [&] {
            daemon.start(QStringLiteral(FAIFOCODE_TEST_DAEMON),
                         {"--socket", socket, "--token-file", token, "--state",
                          directory.filePath("journal.sqlite"), "--codex", fakeProvider});
        };
        startDaemon();
        QVERIFY(daemon.waitForStarted());
        const auto stop = qScopeGuard([&daemon] {
            daemon.terminate();
            if (!daemon.waitForFinished(2000)) {
                daemon.kill();
                daemon.waitForFinished(2000);
            }
        });
        QTRY_VERIFY2_WITH_TIMEOUT(daemonListens(socket), daemon.readAllStandardError().constData(),
                                  30000);
        qputenv("FAIFOCODE_DAEMON_SOCKET", socket.toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", token.toUtf8());
        qputenv("FAIFOCODE_DAEMON_EXECUTABLE", QByteArray(FAIFOCODE_TEST_DAEMON));
        const auto restoreEnvironment = qScopeGuard([this] {
            qputenv("FAIFOCODE_DAEMON_SOCKET", settings_.filePath("isolated.sock").toUtf8());
            qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", settings_.filePath("isolated-token").toUtf8());
            qunsetenv("FAIFOCODE_DAEMON_EXECUTABLE");
        });
        faifocode::remote::DaemonClient client;
        QTRY_VERIFY(client.isReady());
        const QString conversation = "recorded-conversation";
        bool completed = false;
        QJsonArray liveResourceEvents;
        connect(&client, &faifocode::remote::DaemonClient::eventReceived, this,
                [&](const QJsonObject& envelope) {
                    if (envelope.value("session_id") != conversation)
                        return;
                    const auto payload = envelope.value("payload").toObject();
                    const auto type = payload.value("event_type");
                    const auto data = payload.value("data");
                    completed |= type == "turn.completed";
                    if (type == "item.completed" &&
                        data.toObject().value("item").toObject().value("id").toString().startsWith(
                            "resource-")) {
                        auto event = envelope;
                        event.insert("event_type", type);
                        event.insert("payload", data);
                        liveResourceEvents.append(event);
                    }
                });
        bool acknowledged = false;
        QString startError;
        client.call("session.start_turn",
                    {{"prompt", "outside-file-evidence"}, {"worktree_path", worktree}},
                    conversation, 1, [&](const QJsonObject& reply, const QString& error) {
                        acknowledged = reply.value("ok").toBool();
                        startError = error;
                    });
        QTRY_VERIFY(acknowledged || !startError.isEmpty());
        QVERIFY2(acknowledged, qPrintable(startError));
        QTRY_VERIFY(completed);
        opened_.clear();
        QDesktopServices::setUrlHandler("file", this, "recordOpen");
        faifocode::ThemeManager theme(*qApp);
        faifocode::MainWindow window(theme);
        window.openFolder(worktree);
        window.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(window));
        auto* agent = window.findChild<faifocode::AgentWorkspaceView*>();
        auto* manager = window.findChild<faifocode::AgentSessionManager*>();
        QVERIFY(agent && manager);
        const auto* server = manager->findChild<faifocode::CodexAppServer*>();
        QVERIFY(server);
        QTRY_VERIFY(server->hasDaemonSession(conversation));
        manager->selectConversation(agent->activePath(), conversation);
        QTRY_COMPARE(manager->activeConversationId(agent->activePath()), conversation);

        // Files outside the worktree open directly: text in an editor at its line, viewer types
        // in their default app, with or without a recorded read.
        agent->openRelativeFile("../notes.md:2");
        const auto editorOn = [&window](const QString& path) -> faifocode::EditorWidget* {
            for (auto* editor : window.findChildren<faifocode::EditorWidget*>())
                if (editor->document().filePath() == QFileInfo(path).canonicalFilePath())
                    return editor;
            return nullptr;
        };
        QTRY_VERIFY(editorOn(notesPath));
        QCOMPARE(editorOn(notesPath)->currentLine(), 2);
        for (const auto& path : {unverifiedPath, reportPath, imagePath}) {
            const auto before = opened_.size();
            agent->openRelativeFile(path);
            QTRY_COMPARE(opened_.size(), before + 1);
            QCOMPARE(opened_.last().toLocalFile(), QFileInfo(path).canonicalFilePath());
        }

        completed = false;
        acknowledged = false;
        startError.clear();
        client.call("session.start_turn",
                    {{"prompt", "transcript-link-evidence"}, {"worktree_path", worktree}},
                    conversation, 1, [&](const QJsonObject& reply, const QString& error) {
                        acknowledged = reply.value("ok").toBool();
                        startError = error;
                    });
        QTRY_VERIFY(acknowledged || !startError.isEmpty());
        QVERIFY2(acknowledged, qPrintable(startError));
        QTRY_VERIFY(completed);
        const auto eventCursor = [](auto* sessionManager, auto* workspace) -> qint64 {
            for (const auto& row : sessionManager->messages(workspace->activePath())) {
                const auto message = row.toMap();
                if (message.value("body").toString().contains("[Relative file]"))
                    return message.value("resourceEventCursor").toLongLong();
            }
            return 0;
        };
        QTRY_VERIFY(eventCursor(manager, agent) > 0);
        const qint64 cursor = eventCursor(manager, agent);
        bool resolved = false;
        QString resolveError;
        QJsonObject resolution;
        client.call("session.resource.resolve", {{"event_cursor", cursor}, {"path", planPath}},
                    conversation, 1, [&](const QJsonObject& reply, const QString& error) {
                        resolved = true;
                        resolveError = error;
                        resolution = reply;
                    });
        QTRY_VERIFY(resolved);
        QVERIFY2(resolution.value("ok").toBool(),
                 qPrintable(
                     resolveError + " " +
                     QString::fromUtf8(QJsonDocument(resolution).toJson(QJsonDocument::Compact))));
        const auto readingItem = [](QQuickItem* root, const auto& find) -> QObject* {
            if (!root)
                return nullptr;
            if (root->property("body").toString().contains("[Relative file]")) {
                if (auto* text = root->property("readingTextItem").value<QObject*>())
                    return text;
            }
            for (auto* child : root->childItems())
                if (auto* text = find(child, find))
                    return text;
            return nullptr;
        };
        const auto checkOpen = [&readingItem](faifocode::MainWindow& desktop,
                                              faifocode::AgentWorkspaceView* workspace,
                                              const QString& link, const QString& source, int line,
                                              bool clickRendered = false) {
            QSignalSpy messages(desktop.statusBar(), &QStatusBar::messageChanged);
            QSignalSpy refusals(workspace, &faifocode::AgentWorkspaceView::composerErrorOccurred);
            QSignalSpy recordedOpens(workspace,
                                     &faifocode::AgentWorkspaceView::recordedFileOpenRequested);
            QSignalSpy plainOpens(workspace, &faifocode::AgentWorkspaceView::fileOpenRequested);
            QString where;
            QObject* body = nullptr;
            QTRY_VERIFY((body = readingItem(workspace->quickView()->rootObject(), readingItem)));
            if (clickRendered) {
                auto* item = qobject_cast<QQuickItem*>(body);
                QVERIFY(item);
                auto* quickDocument = body->property("textDocument").value<QQuickTextDocument*>();
                QVERIFY(quickDocument);
                auto* document = quickDocument->textDocument();
                const auto position = [&] { return document->toPlainText().indexOf(link); };
                QTRY_VERIFY(position() >= 0);
                const auto block = document->findBlock(position());
                const auto textLine =
                    block.layout()->lineForTextPosition(position() - block.position());
                QVERIFY(textLine.isValid());
                const auto rect = document->documentLayout()->blockBoundingRect(block);
                const QPointF point(rect.left() +
                                        textLine.cursorToX(position() - block.position() + 1),
                                    rect.top() + textLine.y() + textLine.height() / 2);
                // The transcript follows its tail, and rows still being measured can leave the
                // message above the visible part: scroll it in before clicking.
                auto* view = workspace->quickView();
                QQuickItem* list = item->parentItem();
                while (list && !list->property("followTail").isValid())
                    list = list->parentItem();
                const auto inView = [&] {
                    return QRect(QPoint(), view->size())
                        .contains(item->mapToScene(point).toPoint());
                };
                QTRY_VERIFY([&] {
                    if (inView() || !list)
                        return inView();
                    list->setProperty("followTail", false);
                    list->setProperty("contentY", list->property("contentY").toReal() +
                                                      item->mapToScene(point).y() -
                                                      view->height() / 3.0);
                    return inView();
                }());
                const auto scene = item->mapToScene(point).toPoint();
                where = QStringLiteral("(%1,%2) in %3x%4")
                            .arg(scene.x())
                            .arg(scene.y())
                            .arg(workspace->quickView()->width())
                            .arg(workspace->quickView()->height());
                QTest::mouseClick(workspace->quickView(), Qt::LeftButton, Qt::NoModifier, scene);
            } else {
                QVERIFY(QMetaObject::invokeMethod(body, "activateLink", Q_ARG(QVariant, link)));
            }
            const auto opened = [&] {
                const auto* tabs = desktop.findChild<QTabWidget*>("agentDetailTabs");
                const auto* editor =
                    tabs ? qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget()) : nullptr;
                return editor &&
                       editor->document().filePath() == QFileInfo(source).canonicalFilePath() &&
                       editor->currentLine() == line;
            };
            if (!QTest::qWaitFor(opened, 15000)) {
                const auto status =
                    messages.isEmpty() ? QString{} : messages.first().first().toString();
                const auto refusal =
                    refusals.isEmpty() ? QString{} : refusals.first().first().toString();
                QStringList statuses;
                for (const auto& message : messages)
                    statuses << message.first().toString();
                const auto* tabs = desktop.findChild<QTabWidget*>("agentDetailTabs");
                const auto* current = tabs ? tabs->currentWidget() : nullptr;
                const auto* editor = qobject_cast<const faifocode::EditorWidget*>(current);
                const auto detail =
                    QStringLiteral("Link %1 did not open at line %2. Status: %3. Refusal: %4. "
                                   "Click %5, recorded %6, plain %7, current %8 %9:%10")
                        .arg(link)
                        .arg(line)
                        .arg(statuses.join(" | "), refusal, where)
                        .arg(recordedOpens.size())
                        .arg(plainOpens.size())
                        .arg(current ? QString::fromLatin1(current->metaObject()->className())
                                     : QStringLiteral("none"),
                             editor ? editor->document().filePath() : QString{})
                        .arg(editor ? editor->currentLine() : -1);
                QFAIL(qPrintable(detail));
            }
        };
        checkOpen(window, agent, planLink, planPath, 2);

        const auto findVisual = [](QQuickItem* item, const auto& match,
                                   const auto& find) -> QQuickItem* {
            if (!item)
                return nullptr;
            if (match(item))
                return item;
            for (auto* child : item->childItems())
                if (auto* found = find(child, match, find))
                    return found;
            return nullptr;
        };
        enum class ReadOutcome { Opens, Missing, Replaced };
        const auto checkActivityLinks = [&](faifocode::MainWindow& desktop,
                                            faifocode::AgentWorkspaceView* workspace,
                                            const QJsonArray& events,
                                            ReadOutcome outcome = ReadOutcome::Opens) {
            // Use the same projection and QML group as the transcript, but mount the
            // small fixture explicitly so it does not depend on a viewport or scroll state.
            const auto rows = faifocode::agent_message::daemonWindowMessages({{"events", events}});
            QCOMPARE(rows.size(), resourceNames.size());
            auto* root = workspace->quickView()->rootObject();
            QObject* stateStore = nullptr;
            QTRY_VERIFY((stateStore = root->property("transcript").value<QObject*>()));
            QQmlComponent component(workspace->quickView()->engine(),
                                    QUrl("qrc:/agent/TranscriptRemoteGroup.qml"));
            QVERIFY2(component.isReady(), qPrintable(component.errorString()));
            const auto details = QJsonObject::fromVariantMap({{"groupItems", rows}});
            std::unique_ptr<QQuickItem> group(
                qobject_cast<QQuickItem*>(component.createWithInitialProperties({
                    {"host", QVariant::fromValue<QObject*>(workspace)},
                    {"view", QVariant::fromValue(stateStore)},
                    {"groupKey", QStringLiteral("resource-test")},
                    {"detailsData", QString::fromUtf8(QJsonDocument(details).toJson())},
                    {"detailsRef", QString{}},
                    {"preview", QVariant::fromValue<QObject*>(root)},
                    {"width", 600},
                })));
            QVERIFY2(group, qPrintable(component.errorString()));
            auto* view = workspace->quickView();
            group->setParentItem(root);
            group->setZ(100);
            for (const auto& name : resourceNames) {
                const auto path = QDir(worktree).filePath(name);
                const int line = (name == "README.md" || name == "100%20.md") ? 1 : 2;
                const auto matches = [&](QQuickItem* item) {
                    return item->objectName() == "transcriptActivityRow" &&
                           QDir::cleanPath(item->property("target").toString()) == path;
                };
                QQuickItem* row = nullptr;
                QTRY_VERIFY2((row = findVisual(group.get(), matches, findVisual)),
                             qPrintable(name));
                auto* title = row->findChild<QQuickItem*>("transcriptActivityTitle");
                QVERIFY(title && title->isVisible());
                const auto clickTitle = [&] {
                    const auto point = title->mapToScene(QPointF(8, title->height() / 2)).toPoint();
                    QVERIFY(QRect(QPoint(), view->size()).contains(point));
                    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier, point);
                };
                QSignalSpy requests(workspace,
                                    &faifocode::AgentWorkspaceView::recordedFileOpenRequested);
                QSignalSpy rawRequests(workspace,
                                       &faifocode::AgentWorkspaceView::fileOpenRequested);
                // Every message, not the one still showing: a window that resyncs after the
                // daemon restarts moves to the conversation's checkout and says so over it.
                QSignalSpy messages(desktop.statusBar(), &QStatusBar::messageChanged);
                const auto* tabs = desktop.findChild<QTabWidget*>("agentDetailTabs");
                QVERIFY(tabs);
                const auto currentEditor = [&] {
                    return qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget());
                };
                const auto previousTab = tabs->currentWidget();
                const auto tabCount = tabs->count();
                const auto urlCount = opened_.size();
                const auto recordedCursor = row->property("resourceEventCursor").toLongLong();
                QVERIFY(recordedCursor > 0);
                clickTitle();
                QCOMPARE(requests.size(), 1);
                QCOMPARE(requests.first().at(0).toString(),
                         faifocode::agent_message::fileLocation(path, line, {}, {}));
                QCOMPARE(requests.first().at(1).toLongLong(), recordedCursor);
                QVERIFY(rawRequests.isEmpty());
                if (outcome == ReadOutcome::Replaced) {
                    // The recorded path names whatever file is there now, and it opens.
                    QTRY_VERIFY(currentEditor() && currentEditor()->document().filePath() ==
                                                       QFileInfo(path).canonicalFilePath());
                    continue;
                }
                if (outcome == ReadOutcome::Missing) {
                    const auto reportedMissing = [&messages] {
                        return std::any_of(
                            messages.cbegin(), messages.cend(), [](const auto& message) {
                                return message.at(0).toString().startsWith("File not found:");
                            });
                    };
                    QTRY_VERIFY(reportedMissing());
                    QCOMPARE(tabs->currentWidget(), previousTab);
                    QCOMPARE(tabs->count(), tabCount);
                    QCOMPARE(opened_.size(), urlCount);
                    desktop.statusBar()->clearMessage();
                    continue;
                }
                const auto inSourceEditor = [&] {
                    const auto* editor = currentEditor();
                    return editor &&
                           editor->document().filePath() == QFileInfo(path).canonicalFilePath();
                };
                QTRY_VERIFY(inSourceEditor());
                QCOMPARE(currentEditor()->currentLine(), line);
                if (line > 1)
                    currentEditor()->goToLine(1);
                // Opening the editor moves keyboard focus out of the embedded QML window, and
                // the editor can take it back once more after the click returns, so focus the
                // row until it keeps it.
                QTRY_VERIFY([&] {
                    desktop.activateWindow();
                    view->requestActivate();
                    row->forceActiveFocus(Qt::TabFocusReason);
                    return view->isActive() && row->hasActiveFocus();
                }());
                QTest::keyClick(view, Qt::Key_Return);
                QCOMPARE(requests.size(), 2);
                QTRY_VERIFY(inSourceEditor() && currentEditor()->currentLine() == line);

                // Without its source event the row's absolute path still opens.
                QVERIFY(row->setProperty("resourceEventCursor", 0));
                clickTitle();
                QCOMPARE(requests.size(), 2);
                QCOMPARE(rawRequests.size(), 1);
                QTRY_VERIFY(inSourceEditor());
                QVERIFY(row->setProperty("resourceEventCursor", recordedCursor));
                QVERIFY(QMetaObject::invokeMethod(row, "setExpanded", Q_ARG(QVariant, true)));
                auto* button = row->findChild<QQuickItem*>("openActivityResource");
                QVERIFY(button && button->isVisible() && button->isEnabled());
                requests.clear();
                QVERIFY(QMetaObject::invokeMethod(button, "click"));
                QCOMPARE(requests.size(), 1);
                QCOMPARE(requests.first().at(0).toString(),
                         QString::fromLatin1(
                             QUrl::toPercentEncoding(row->property("target").toString())));
                QVERIFY(requests.first().at(1).toLongLong() > 0);
                QTRY_VERIFY(inSourceEditor());
                QVERIFY(QMetaObject::invokeMethod(row, "setExpanded", Q_ARG(QVariant, false)));
            }
        };

        QCOMPARE(liveResourceEvents.size(), resourceNames.size());
        checkActivityLinks(window, agent, liveResourceEvents);
        if (QTest::currentTestFailed())
            return;

        bool switched = false;
        bool switchAnswered = false;
        QString switchError;
        manager->executionWorktreeCommand(
            agent->activePath(), "session.worktree.switch",
            {{"worktree_path", linked}, {"expected_context_revision", 1}},
            [&](const QJsonObject& reply, const QString& error) {
                switchAnswered = true;
                switched = reply.value("ok").toBool();
                switchError =
                    error.isEmpty()
                        ? QString::fromUtf8(QJsonDocument(reply).toJson(QJsonDocument::Compact))
                        : error;
            });
        QTRY_VERIFY(switchAnswered);
        QVERIFY2(switched, qPrintable(switchError));
        QTRY_COMPARE(agent->executionPath(), QFileInfo(linked).canonicalFilePath());
        QTRY_COMPARE(agent->property("executionBranch").toString(),
                     QStringLiteral("linked-branch"));
        // Reading a worktree's setup leaves the conversation's place and branch as they are.
        QSignalSpy moved(manager, &faifocode::AgentSessionManager::executionContextChanged);
        for (const auto* type : {"session.setup.preview", "session.setup.status"}) {
            bool read = false;
            manager->executionWorktreeCommand(agent->activePath(), type, {},
                                              [&](const QJsonObject& reply, const QString&) {
                                                  read = reply.value("ok").toBool();
                                              });
            QTRY_VERIFY2(read, type);
        }
        for (const auto& change : std::as_const(moved))
            QCOMPARE(change.at(2).toString(), QStringLiteral("linked-branch"));
        QCOMPARE(agent->property("executionBranch").toString(), QStringLiteral("linked-branch"));
        checkOpen(window, agent, "Relative file", sourcePath, 2, true);
        checkOpen(window, agent, "Parentheses", parenPath, 1, true);
        checkOpen(window, agent, absoluteLink, sourcePath, 3);
        checkOpen(window, agent, planLink, planPath, 2);
        QCOMPARE(agent->executionPath(), QFileInfo(linked).canonicalFilePath());
        agent->openTranscriptFileLink("missing.md", cursor);
        QTRY_VERIFY2(window.statusBar()->currentMessage().contains("missing from its source"),
                     qPrintable(window.statusBar()->currentMessage()));
        // A path the reply names only as text opens from the checkout the turn ran in.
        const auto readmeEditor = [&]() -> faifocode::EditorWidget* {
            const auto* tabs = window.findChild<QTabWidget*>("agentDetailTabs");
            auto* editor =
                tabs ? qobject_cast<faifocode::EditorWidget*>(tabs->currentWidget()) : nullptr;
            return editor && editor->document().filePath() ==
                                 QFileInfo(QDir(worktree).filePath("README.md")).canonicalFilePath()
                       ? editor
                       : nullptr;
        };
        agent->openTranscriptFileLink("README.md:2", cursor);
        QTRY_VERIFY2(readmeEditor() && readmeEditor()->currentLine() == 2,
                     qPrintable(window.statusBar()->currentMessage()));
        // The activity rows below expect a file that was not moved off its first line.
        readmeEditor()->goToLine(1);
        agent->openTranscriptFileLink("../outside.md", cursor);
        QTRY_VERIFY2(window.statusBar()->currentMessage().contains("no verified source"),
                     qPrintable(window.statusBar()->currentMessage()));

        QCOMPARE(liveResourceEvents.size(), resourceNames.size());
        checkActivityLinks(window, agent, liveResourceEvents);
        if (QTest::currentTestFailed())
            return;

        faifocode::MainWindow restored(theme);
        restored.openFolder(worktree);
        restored.show();
        QVERIFY(sidebar_destinations::openAgentWorkspace(restored));
        auto* restoredAgent = restored.findChild<faifocode::AgentWorkspaceView*>();
        auto* restoredManager = restored.findChild<faifocode::AgentSessionManager*>();
        QVERIFY(restoredAgent && restoredManager);
        const auto* restoredServer = restoredManager->findChild<faifocode::CodexAppServer*>();
        QVERIFY(restoredServer);
        QTRY_VERIFY(restoredServer->hasDaemonSession(conversation));
        restoredManager->selectConversation(restoredAgent->activePath(), conversation);
        QTRY_COMPARE(eventCursor(restoredManager, restoredAgent), cursor);
        checkOpen(restored, restoredAgent, planLink, planPath, 2);
        checkOpen(restored, restoredAgent, "Relative file", sourcePath, 2, true);
        auto* transcriptRoot = restoredAgent->quickView()->rootObject();
        const auto isFileActivity = [&planPath](QQuickItem* item) {
            return item->objectName() == "transcriptActivityRow" &&
                   item->property("singleFilePath").toString() == planPath;
        };
        const auto isChangedGroup = [](QQuickItem* item) {
            const auto subtype = item->property("subtype").toString();
            return item->property("groupLeader").toBool() &&
                   (subtype == "fileChange" ||
                    (subtype == "daemonGroup" && item->property("groupSummary")
                                                     .toString()
                                                     .contains("edited", Qt::CaseInsensitive)));
        };
        QTRY_VERIFY(findVisual(transcriptRoot, isFileActivity, findVisual) ||
                    findVisual(transcriptRoot, isChangedGroup, findVisual));
        if (auto* group = findVisual(transcriptRoot, isChangedGroup, findVisual);
            group && !group->property("groupExpanded").toBool()) {
            const auto isGroupHeader = [](QQuickItem* item) {
                return item->objectName() == "transcriptGroupHeader";
            };
            auto* header = findVisual(group, isGroupHeader, findVisual);
            QVERIFY(header);
            QVERIFY(QMetaObject::invokeMethod(header, "clicked"));
        }
        QQuickItem* activity = nullptr;
        QTRY_VERIFY((activity = findVisual(transcriptRoot, isFileActivity, findVisual)));
        auto* fileMenu = activity->findChild<QObject*>("changedFileContextMenu");
        QVERIFY(fileMenu);
        QVERIFY(fileMenu->property("resourceEventCursor").toLongLong() > 0);
        auto* openAction = fileMenu->findChild<QObject*>("openChangedFileAction");
        QVERIFY(openAction && openAction->property("enabled").toBool());
        QVERIFY(QMetaObject::invokeMethod(openAction, "triggered"));
        auto* openedTabs = restored.findChild<QTabWidget*>("agentDetailTabs");
        QVERIFY(openedTabs);
        const auto currentFile = [&]() -> QString {
            auto* editor = qobject_cast<faifocode::EditorWidget*>(openedTabs->currentWidget());
            return editor ? editor->document().filePath() : QString{};
        };
        QTRY_COMPARE(currentFile(), QFileInfo(planPath).canonicalFilePath());
        const auto loadReads = [&](faifocode::remote::DaemonClient& replayClient,
                                   QJsonArray& events) {
            QJsonObject replay;
            replayClient.call("session.events_after",
                              {{"after_cursor", 0}, {"compact_completed", true}}, conversation, 1,
                              [&](const QJsonObject& reply, const QString&) { replay = reply; });
            QTRY_VERIFY(replay.value("ok").toBool());
            for (const auto& value : replay.value("events").toArray()) {
                const auto event = value.toObject();
                const auto item = event.value("payload").toObject().value("item").toObject();
                if (event.value("event_type") == "item.completed" &&
                    item.value("id").toString().startsWith("resource-"))
                    events.append(event);
            }
            QCOMPARE(events.size(), resourceNames.size());
        };
        QJsonArray replayResourceEvents;
        loadReads(client, replayResourceEvents);
        checkActivityLinks(restored, restoredAgent, replayResourceEvents);
        if (QTest::currentTestFailed())
            return;
        if (const auto captures = qEnvironmentVariable("FAIFOCODE_PLANNING_CAPTURE_DIR");
            !captures.isEmpty()) {
            QVERIFY(QDir().mkpath(captures));
            auto& appearance = faifo::Appearance::instance();
            const auto previousZoom = appearance.zoom();
            const auto restoreZoom = qScopeGuard([&] { appearance.setZoom(previousZoom); });
            restored.resize(1400, 900);
            for (const auto mode :
                 {faifocode::ThemeManager::Mode::Light, faifocode::ThemeManager::Mode::Dark}) {
                theme.setMode(mode);
                appearance.setZoom(mode == faifocode::ThemeManager::Mode::Light ? 1.0 : 1.25);
                QCoreApplication::processEvents();
                auto* tabs = restored.findChild<QTabWidget*>("agentDetailTabs");
                QVERIFY(tabs && tabs->currentWidget());
                const QString name =
                    mode == faifocode::ThemeManager::Mode::Light ? "light" : "dark";
                QVERIFY(tabs->grab().save(QDir(captures).filePath("editor-" + name + ".png")));
            }
        }

#if defined(Q_OS_WIN)
        daemon.kill(); // terminate() posts WM_CLOSE, which a console process never reads.
#else
        daemon.terminate();
#endif
        QVERIFY(daemon.waitForFinished(5000));
        startDaemon();
        QVERIFY(daemon.waitForStarted());
        QTRY_VERIFY2_WITH_TIMEOUT(daemonListens(socket), daemon.readAllStandardError().constData(),
                                  30000);
        faifocode::remote::DaemonClient restartedClient;
        QTRY_VERIFY(restartedClient.isReady());
        QJsonArray restartedReadEvents;
        loadReads(restartedClient, restartedReadEvents);
        QCOMPARE(restartedReadEvents, replayResourceEvents);
        checkActivityLinks(restored, restoredAgent, restartedReadEvents);
        if (QTest::currentTestFailed())
            return;

        for (const auto& name : resourceNames)
            QVERIFY(QFile::remove(QDir(worktree).filePath(name)));
        checkActivityLinks(restored, restoredAgent, restartedReadEvents, ReadOutcome::Missing);
        if (QTest::currentTestFailed())
            return;

        // A replacement checkout at the recorded path opens its own files.
#if defined(Q_OS_WIN)
        // The open windows watch the repository, and Windows does not rename a watched
        // directory, so another history takes over the checkout in place.
        QVERIFY(git(worktree, {"checkout", "--orphan", "replacement"}));
#else
        QVERIFY(QDir().rename(worktree, directory.filePath("parked")));
        QVERIFY(QDir().mkpath(worktree));
        QVERIFY(git(worktree, {"init", "-b", "replacement"}));
#endif
        for (const auto& name : resourceNames) {
            QFile file(QDir(worktree).filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("replacement checkout\n") > 0);
        }
        checkActivityLinks(window, agent, liveResourceEvents, ReadOutcome::Replaced);
        if (!QTest::currentTestFailed())
            checkActivityLinks(restored, restoredAgent, replayResourceEvents,
                               ReadOutcome::Replaced);
    }

  private:
    QTemporaryDir settings_;
    QList<QUrl> opened_;
};

QTEST_MAIN(TranscriptFileOpeningTest)
#include "TranscriptFileOpeningTest.moc"
