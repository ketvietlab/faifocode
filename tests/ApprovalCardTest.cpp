// The approval cards of This Mac (QML) and of a remote machine (widgets) show the same: all of
// what will run, or that some of it is not there. With FAIFOCODE_APPROVAL_CAPTURE set to a
// folder, each case is saved there in light and dark as review evidence.
#include "AgentWorkspaceViewTest.h"
#include "FaifoAppearance.h"
#include "FaifoQuestionCard.h"
#include "FakeMachineBackend.h"
#include "MachineHosts.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/ApprovalDetails.h"
#include "agent/DaemonTranscriptProjection.h"
#include "machine/MachineCatalog.h"
#include "machine/MachineWorkspaceView.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QDir>
#include <QJsonArray>
#include <QLabel>
#include <QQuickItem>
#include <QQuickView>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextEdit>
#include <QtTest>

#include <utility>

using namespace faifocode;
using namespace faifocode::test;
using agent_workspace_test::findVisibleItem;
using agent_workspace_test::testPalette;

namespace {

const QString multiLine = QStringLiteral("set -e\n"
                                         "cmake --preset dev\n"
                                         "cmake --build --preset dev -j 6\n"
                                         "ctest --preset dev --output-on-failure");

QJsonObject backgroundRequest(const QString& command) {
    return {{"approval_id", "ap-1"},
            {"kind", "approval"},
            {"background_task", true},
            {"title", "Build and test"},
            {"reason", "Run in the background: Build and test?"},
            {"cwd", "/Users/dev/projects/sample-app"},
            {"command", command},
            {"command_complete", true}};
}

QString longCommand() {
    QStringList lines{"python3 - <<'PY'"};
    for (int index = 1; index <= 160; ++index)
        lines.append(QString("print('step %1 of the generated report')").arg(index));
    lines.append("PY");
    lines.append("echo the-last-command");
    return lines.join(u'\n');
}

// As AgentSessionManager builds the row of a pending approval.
QVariantMap approvalRow(const QJsonObject& request) {
    const auto details = agent_message::approvalCardData(request);
    return {{"messageKey", "permission"},
            {"kind", "tool"},
            {"category", "activity"},
            {"subtype", "approval"},
            {"turnId", "turn-1"},
            {"body", request.value("reason").toString()},
            {"command", details.value("command")},
            {"approvalData", details},
            {"target", agent_message::approvalToolLabel(request)},
            {"running", true},
            {"questionAnswers", QVariantMap{}},
            {"questions",
             QVariantList{QVariantMap{
                 {"id", "decision"},
                 {"question", request.value("reason").toString()},
                 {"options", QVariantList{QVariantMap{{"id", "a"}, {"label", "Accept"}},
                                          QVariantMap{{"id", "d"}, {"label", "Decline"}}}}}}},
            {"filePath", ""}};
}

struct LocalCard {
    AgentWorkspaceView view;
    QQuickItem* card = nullptr;

    bool open(const QJsonObject& request) {
        view.applyTheme(testPalette());
        view.resize(900, 760);
        view.show();
        view.resetMessages(
            {QVariantMap{{"messageKey", "u"}, {"kind", "user"}, {"body", "Build it"}},
             approvalRow(request)},
            "workspace:approval");
        return QTest::qWaitFor([this] {
            card = findVisibleItem(view.quickView()->rootObject(), "approvalPendingCard");
            return card != nullptr && card->height() > 0;
        });
    }
    QQuickItem* shown(const QString& name) const { return findVisibleItem(card, name); }
    QString text(const QString& name, const char* property = "text") const {
        const auto* item = shown(name);
        return item != nullptr ? item->property(property).toString() : QString();
    }
    qreal bottom(const QString& name) const {
        const auto* item = shown(name);
        return item->mapRectToItem(card, item->boundingRect()).bottom();
    }
};

struct RemoteCard {
    FakeMachineBackend ssh{"fp-ssh", Route::Ssh};
    MachineCatalog catalog;
    MachineWorkspaceView view{&catalog};

    bool open(const QJsonObject& request) {
        auto base = sshHost();
        ssh.answer = [base, request](const FakeMachineBackend::Call& call, QJsonObject* result,
                                     QString* error) {
            if (call.operation == "pendingApprovals")
                *result = {{"pending_approvals", QJsonArray{request}}};
            else
                base(call, result, error);
        };
        view.resize(900, 760);
        view.show();
        catalog.setBackend(&ssh);
        if (!QTest::qWaitFor([this] { return catalog.conversations().size() == 1; }))
            return false;
        view.openConversation("linux-1");
        // Qt shows and polishes the new card on a later pass of the event loop. A theme change
        // before that is undone: polishing puts back the colours saved at creation.
        return QTest::qWaitFor(
            [this] { return card() != nullptr && card()->isVisible() && card()->height() > 0; });
    }
    faifo::QuestionCard* card() const {
        return view.findChild<faifo::QuestionCard*>("machineApprovalCard");
    }
    QString code(const QString& name) const {
        const auto* text = view.findChild<QTextEdit*>(name + "Text");
        return text != nullptr ? text->toPlainText() : QString();
    }
    QString label(const QString& name) const {
        const auto* label = view.findChild<QLabel*>(name);
        return label != nullptr ? label->text() : QString();
    }
};

// As the application: one, before any window.
ThemeManager* appTheme = nullptr;

template <typename Grab> void capture(const QString& name, Grab grab) {
    const auto folder = qEnvironmentVariable("FAIFOCODE_APPROVAL_CAPTURE");
    if (folder.isEmpty())
        return;
    for (const auto& [mode, suffix] : {std::pair{ThemeManager::Mode::Dark, "dark"},
                                       std::pair{ThemeManager::Mode::Light, "light"}}) {
        appTheme->previewMode(mode);
        QImage image = grab(appTheme->palette());
        QVERIFY(image.save(QDir(folder).filePath(name + "-" + suffix + ".png")));
    }
}

void captureLocal(LocalCard& local, const QString& name) {
    capture("this-mac-" + name, [&](const ThemePalette& palette) {
        local.view.applyTheme(palette);
        QTest::qWait(250);
        return local.view.quickView()->grabWindow();
    });
}

void captureRemote(RemoteCard& remote, const QString& name) {
    capture("remote-" + name, [&](const ThemePalette&) {
        QTest::qWait(250);
        return remote.view.grab().toImage();
    });
}

} // namespace

class ApprovalCardTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        appTheme = new ThemeManager(*qApp);
        appTheme->previewMode(ThemeManager::Mode::Light);
    }
    void cleanupTestCase() { delete std::exchange(appTheme, nullptr); }
    void theQuestionTheDirectoryAndEveryLineAreShown() {
        const auto request = backgroundRequest(multiLine);
        LocalCard local;
        QVERIFY(local.open(request));
        QCOMPARE(local.card->property("label").toString(), "Approval needed · Background task");
        QCOMPARE(local.text("approvalCommand", "code"), multiLine);
        QCOMPARE(local.text("approvalDirectory"), "Runs in /Users/dev/projects/sample-app");
        QVERIFY(local.text("approvalCommandNote").startsWith("4 lines, "));
        QVERIFY(!local.shown("approvalNotice"));
        QVERIFY(!local.shown("approvalEnvironment"));
        captureLocal(local, "multi-line");

        RemoteCard remote;
        QVERIFY(remote.open(request));
        QCOMPARE(remote.card()->label(), "Approval needed · Background task");
        QCOMPARE(remote.card()->question(), "Run in the background: Build and test?");
        QCOMPARE(remote.code("machineApprovalCommand"), multiLine);
        QCOMPARE(remote.label("machineApprovalDirectory"),
                 "Runs in /Users/dev/projects/sample-app");
        QVERIFY(remote.label("machineApprovalCommandNote").startsWith("4 lines, "));
        QVERIFY(!remote.view.findChild<QWidget*>("machineApprovalNotice"));
        captureRemote(remote, "multi-line");
    }

    // The buttons and the note on how much there is come after the end of the command.
    void aLongCommandIsReadBeforeTheButtons() {
        const auto command = longCommand();
        LocalCard local;
        QVERIFY(local.open(backgroundRequest(command)));
        QCOMPARE(local.text("approvalCommand", "code"), command);
        QVERIFY(local.text("approvalCommandNote").startsWith("163 lines, "));
        QVERIFY(local.shown("approvalCommand")->height() > 160 * 12);
        QTRY_VERIFY(local.bottom("approvalCommandNote") > local.bottom("approvalCommand"));
        QVERIFY(local.bottom("approvalAcceptButton") > local.bottom("approvalCommandNote"));
        captureLocal(local, "long");

        RemoteCard remote;
        QVERIFY(remote.open(backgroundRequest(command)));
        QCOMPARE(remote.code("machineApprovalCommand"), command);
        auto* scroll = remote.view.findChild<QScrollArea*>("machineApprovalScroll");
        QVERIFY(scroll);
        // The conversation keeps its window; the card scrolls to its buttons.
        QTRY_VERIFY(scroll->height() <= remote.view.height() / 2 + 1);
        QCOMPARE(remote.view.height(), 760);
        QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
        auto* accept = remote.view.findChild<QAbstractButton*>("machineApprove");
        QVERIFY(accept && accept->visibleRegion().isEmpty());
        captureRemote(remote, "long");
        // The end moves until the card has its final height.
        QTRY_VERIFY(([&] {
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
            return !accept->visibleRegion().isEmpty();
        })());
        const auto* text = remote.view.findChild<QTextEdit*>("machineApprovalCommandText");
        QVERIFY(text->height() >= qFloor(text->document()->size().height()));
        captureRemote(remote, "long-end");
    }

    // Blank lines or spaces cannot push a part of the command out of sight without a sign.
    void gapsAreCountedAndLongLinesWrap() {
        const QString command = "echo start" + QString(80, '\n') + "echo below;" +
                                QString(400, ' ') + "echo right" + QString(500, 'x');
        LocalCard local;
        QVERIFY(local.open(backgroundRequest(command)));
        for (const auto* gap : {"79 blank lines in a row", "400 spaces in a row"})
            QVERIFY2(local.text("approvalCommandNote").contains(gap),
                     qPrintable(local.text("approvalCommandNote")));
        captureLocal(local, "gaps");

        RemoteCard remote;
        QVERIFY(remote.open(backgroundRequest(command)));
        QVERIFY(remote.label("machineApprovalCommandNote").contains("79 blank lines in a row"));
        const auto* text = remote.view.findChild<QTextEdit*>("machineApprovalCommandText");
        QTRY_VERIFY(text->document()->idealWidth() <= text->viewport()->width() + 1);
        QTRY_VERIFY(text->height() >= qFloor(text->document()->size().height()));
        captureRemote(remote, "gaps");
    }

    void environmentChangesAreListed() {
        auto request = backgroundRequest("npm run deploy");
        request.insert("reason", "Run in the background: Deploy?\nIt sets these environment "
                                 "variables: NODE_OPTIONS, STAGE. It removes: HTTP_PROXY.");
        request.insert(
            "environment",
            QJsonArray{QJsonObject{{"name", "HTTP_PROXY"}, {"removed", true}},
                       QJsonObject{{"name", "NODE_OPTIONS"}, {"value", "--require ./trace.js"}},
                       QJsonObject{{"name", "STAGE"}, {"value", "production"}}});
        const QString listed =
            "HTTP_PROXY (removed)\nNODE_OPTIONS=--require ./trace.js\nSTAGE=production";
        LocalCard local;
        QVERIFY(local.open(request));
        QCOMPARE(local.text("approvalEnvironment", "code"), listed);
        QCOMPARE(local.text("approvalCommand", "code"), "npm run deploy");
        captureLocal(local, "environment");

        RemoteCard remote;
        QVERIFY(remote.open(request));
        QCOMPARE(remote.code("machineApprovalEnvironment"), listed);
        QCOMPARE(remote.code("machineApprovalCommand"), "npm run deploy");
        captureRemote(remote, "environment");
    }

    // What a provider asks for itself, as the daemon words it (CodexApprovals.h).
    void aProvidersQuestionIsShown_data() {
        QTest::addColumn<QJsonObject>("request");
        QTest::addColumn<QString>("label");
        const auto provider = [](const QString& type, const QString& reason, const QString& command,
                                 const bool complete) {
            return QJsonObject{{"approval_id", "ap-1"}, {"kind", "approval"},
                               {"request_type", type},  {"reason", reason},
                               {"command", command},    {"command_complete", complete}};
        };
        QTest::newRow("file-change")
            << provider("file_change", "Add the release notes",
                        "Add /w/app/NOTES.md\nEdit /w/app/main.cpp\n  and move it to "
                        "/w/app/src/main.cpp\n\nAdd /w/app/NOTES.md:\n  # 1.2\n\n"
                        "Edit /w/app/main.cpp\n  and move it to /w/app/src/main.cpp:\n"
                        "  @@ -1 +1 @@\n  -int old;\n  +int fresh;",
                        true)
            << "Approval needed · File change";
        QTest::newRow("file-change-unknown")
            << provider("file_change", "Codex has not said which files it wants to change.", "",
                        false)
            << "Approval needed · File change";
        auto tool = provider("mcp_tool_call", "Allow docs to run tool \"publish\"?",
                             "publish: {\n    \"draft\": false,\n    \"page\": \"home\"\n}", true);
        tool.insert("server_name", "docs");
        tool.insert("tool_title", "Publish a page");
        QTest::newRow("tool") << tool << "Approval needed · docs.Publish a page";
        auto command = provider("command",
                                "Fetch the packages\nIt asks to connect to registry.example.com "
                                "(https).\nIt also asks for these permissions:\n- use the network\n"
                                "- change /w/cache",
                                "npm install", true);
        command.insert("cwd", "/w/app");
        QTest::newRow("command-permissions") << command << "Approval needed · Command";
        QTest::newRow("terminal-input")
            << provider("command",
                        "This types into terminal 12, which is already running. What it types "
                        "comes after that number. Codex does not say here what runs in that "
                        "terminal.\nThat terminal was started in /w/app.",
                        "write_stdin --session-id 12 'yes\n'", true)
            << "Approval needed · Command";
    }
    void aProvidersQuestionIsShown() {
        QFETCH(QJsonObject, request);
        QFETCH(QString, label);
        const auto command = request.value("command").toString();
        const auto reason = request.value("reason").toString();
        const QString name = QTest::currentDataTag();
        LocalCard local;
        QVERIFY(local.open(request));
        QCOMPARE(local.card->property("label").toString(), label);
        QCOMPARE(local.shown("approvalCommand") != nullptr, !command.isEmpty());
        QCOMPARE(local.text("approvalCommand", "code"), command);
        QVERIFY(!local.shown("approvalNotice"));
        captureLocal(local, name);

        RemoteCard remote;
        QVERIFY(remote.open(request));
        QCOMPARE(remote.card()->label(), label);
        QCOMPARE(remote.card()->question(), reason);
        QCOMPARE(remote.code("machineApprovalCommand"), command);
        captureRemote(remote, name);
    }

    // An older daemon says nothing about what it left out, so the card does.
    void anOlderDaemonsQuestionSaysItMayBeIncomplete() {
        const QJsonObject request{{"approval_id", "ap-1"},
                                  {"kind", "approval"},
                                  {"background_task", true},
                                  {"title", "Only the title"},
                                  {"cwd", "/w"},
                                  {"command", QString("make") + QChar(0x202E) + " all"}};
        LocalCard local;
        QVERIFY(local.open(request));
        QVERIFY(local.text("approvalNotice", "message").contains("older version"));
        QCOMPARE(local.text("approvalCommand", "code"), "make\\u{202E} all");
        captureLocal(local, "older-daemon");

        RemoteCard remote;
        QVERIFY(remote.open(request));
        QVERIFY(remote.view.findChild<QWidget*>("machineApprovalNotice"));
        // The title used to be all a remote card showed.
        QCOMPARE(remote.code("machineApprovalCommand"), "make\\u{202E} all");
        captureRemote(remote, "older-daemon");
    }

    // The text follows the theme, and a block is no taller than its lines.
    void theRemoteCardFollowsTheThemeAndItsText() {
        const QJsonObject request{{"approval_id", "ap-1"},
                                  {"kind", "approval"},
                                  {"background_task", true},
                                  {"cwd", "/w"},
                                  {"command", "make"}};
        RemoteCard remote;
        QVERIFY(remote.open(request));
        const auto* text = remote.view.findChild<QTextEdit*>("machineApprovalCommandText");
        const auto* block = remote.view.findChild<QWidget*>("machineApprovalCommand");
        QVERIFY(text && block);
        QTRY_VERIFY(block->height() <= text->height() + 48);
        QTRY_VERIFY(text->height() < 40);
        for (const auto mode : {ThemeManager::Mode::Dark, ThemeManager::Mode::Light}) {
            appTheme->previewMode(mode);
            // Colours that a later event puts back would pass right after the change.
            QTest::qWait(50);
            const bool dark = mode == ThemeManager::Mode::Dark;
            QCOMPARE(text->palette().color(QPalette::Text).lightness() > 128, dark);
            for (const auto* label : remote.card()->findChildren<QLabel*>())
                if (label->objectName() == "machineApprovalDirectory" ||
                    label->text() == remote.card()->question())
                    QCOMPARE(label->palette().color(QPalette::WindowText).lightness() > 128, dark);
        }
    }

    void whatAnAgentWroteIsNotMarkup() {
        auto request = backgroundRequest("echo '<b>bold</b>'");
        request.insert("reason", "Run in the background: <b>Safe</b><!-- x -->?");
        RemoteCard remote;
        QVERIFY(remote.open(request));
        for (const auto* label : remote.card()->findChildren<QLabel*>())
            QCOMPARE(label->textFormat(), Qt::PlainText);
        QCOMPARE(remote.card()->question(), "Run in the background: <b>Safe</b><!-- x -->?");
        QCOMPARE(remote.code("machineApprovalCommand"), "echo '<b>bold</b>'");
    }

    void detailsNeverEscapeTwice() {
        auto request = backgroundRequest("echo \\u{202E}");
        QCOMPARE(agent_message::approvalCardData(request).value("command").toString(),
                 "echo \\u{202E}");
        request.insert("command_complete", false);
        QVERIFY(agent_message::approvalCardData(request).value("notice").toString().isEmpty());
        // A question without a command has nothing to be incomplete.
        QVERIFY(agent_message::approvalCardData({{"reason", "Allow the change?"}})
                    .value("notice")
                    .toString()
                    .isEmpty());
    }
};

QTEST_MAIN(ApprovalCardTest)
#include "ApprovalCardTest.moc"
