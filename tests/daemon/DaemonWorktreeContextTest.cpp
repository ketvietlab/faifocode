#include "FakeClaude.h"
#include "FakeCodex.h"
#include "FakeCursor.h"
#include "LocalOwnerRequest.h"
#include "TestPaths.h"
#include "TestSymlink.h"
#include "protocol/DaemonProtocol.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "providers/CursorAdapter.h"
#include "runtime/ResponseGuidance.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "teams/Team.h"

#include "RetiredProviders.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

using namespace faifocode::daemon;

namespace {
bool git(const QString& root, const QStringList& args) {
    QProcess process;
    process.start("git", QStringList{"-C", root} + args);
    return process.waitForFinished(5000) && process.exitStatus() == QProcess::NormalExit &&
           process.exitCode() == 0;
}

QJsonObject request(const QString& type, const QString& id, const QJsonObject& payload = {}) {
    return {{"protocol_version", 0},   {"message_type", type},
            {"message_id", id},        {"session_id", "conversation"},
            {"session_generation", 1}, {"sent_at", protocol::timestamp()},
            {"payload", payload}};
}

struct Fixture {
    QTemporaryDir directory;
    QString a{directory.filePath("repo")};
    QString b{directory.filePath("feature")};
    QString log{directory.filePath("provider.log")};
    std::unique_ptr<LocalJournal> journal;
    std::unique_ptr<CodexAdapter> provider;
    std::unique_ptr<SessionHost> host;

    bool initialize() {
        if (!directory.isValid() || !QDir().mkpath(a) || !git(a, {"init", "-b", "main"}) ||
            !git(a, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                     "commit.gpgsign=false", "commit", "--allow-empty", "-m", "fixture"}) ||
            !git(a, {"worktree", "add", "-b", "feature", b}))
            return false;
        a = QFileInfo(a).canonicalFilePath();
        b = QFileInfo(b).canonicalFilePath();
        const auto executable = directory.filePath(fixtureName("fake-codex"));
        if (!writeFakeCodex(executable, log))
            return false;
        journal = std::make_unique<LocalJournal>(directory.filePath("journal.sqlite"));
        StoredSession session;
        session.id = "conversation";
        session.worktreePath = a;
        session.adapter = "codex";
        session.state = "ready";
        if (!journal->isOpen() || !journal->upsertSession(session))
            return false;
        provider = std::make_unique<CodexAdapter>(executable);
        host = std::make_unique<SessionHost>(journal.get(), provider.get());
        return true;
    }
    QJsonObject call(const QString& type, const QString& id, QJsonObject payload = {}) {
        return host->handleCommand(request(type, id, payload), "isolated-context-test");
    }
    QJsonObject move(const QString& path, int revision, const QString& id) {
        return call("session.worktree.switch", id,
                    {{"worktree_path", path}, {"expected_context_revision", revision}});
    }
    QByteArray output() const {
        QFile file(log);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    }
};
} // namespace

class DaemonWorktreeContextTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        // Cursor is retired; this covers the code that stays.
        faifocode::retired_providers::list().clear();
    }
    void newConversationSnapshotsRepositoryIdentity_data() {
        QTest::addColumn<QString>("kind");
        for (const auto* kind : {"linked-worktree", "no-repository", "repository"})
            QTest::newRow(kind) << QString::fromLatin1(kind);
    }
    void newConversationSnapshotsRepositoryIdentity() {
        QFETCH(QString, kind);
        Fixture f;
        QVERIFY(f.initialize());
        auto path = f.b;
        auto expected = f.a;
        if (kind != QStringLiteral("linked-worktree")) {
            path = f.directory.filePath(kind);
            QVERIFY(QDir().mkpath(path));
            if (kind == QStringLiteral("repository")) {
                QVERIFY(git(path, {"init", "-b", "main"}));
                expected = QFileInfo(path).canonicalFilePath();
            } else {
                expected.clear();
            }
        }
        auto start = request("session.start_turn", "new-placement",
                             {{"prompt", "hello"}, {"worktree_path", path}});
        start.insert("session_id", "new-conversation");
        const auto reply = f.host->handleCommand(start, "isolated-context-test");
        QVERIFY2(reply.value("ok").toBool(),
                 qPrintable(QString::fromUtf8(QJsonDocument(reply).toJson())));
        const auto listed = f.call("session.list", "placement-list");
        bool found = false;
        for (const auto& value : listed.value("sessions").toArray()) {
            const auto row = value.toObject();
            if (row.value("session_id") != QStringLiteral("new-conversation"))
                continue;
            found = true;
            QVERIFY(row.value("sidebar_repository_path").isString());
            QCOMPARE(row.value("sidebar_repository_path").toString(), expected);
            QCOMPARE(row.value("worktree_path").toString(), QFileInfo(path).canonicalFilePath());
        }
        QVERIFY(found);
        const auto records = f.journal->readSessions();
        QVERIFY(records);
        for (const auto& session : *records)
            if (session.id == QStringLiteral("new-conversation")) {
                QVERIFY(session.sidebarRepository);
                QCOMPARE(*session.sidebarRepository, expected);
            }
        const auto workspaces =
            f.call("workspace.list", "placement-workspaces").value("workspaces").toArray();
        bool workspaceFound = false;
        for (const auto& value : workspaces) {
            const auto row = value.toObject();
            if (row.value("path").toString() != QFileInfo(path).canonicalFilePath())
                continue;
            workspaceFound = true;
            QVERIFY(row.value("sidebar_repository_visible").isBool());
            QCOMPARE(row.value("sidebar_repository_visible").toBool(), !expected.isEmpty());
        }
        QVERIFY(workspaceFound);
    }
    void sessionListingResolvesLegacyAndKnownNavigationToTheMainCheckout() {
        Fixture f;
        QVERIFY(f.initialize());
        f.host.reset();
        StoredSession session{"legacy-linked", f.b, "codex", {}, {}, "ready"};
        QVERIFY(f.journal->upsertSession(session));
        QVERIFY(f.journal->rememberWorktree(f.b));
        QVERIFY(f.journal->rememberWorktreeRepository(f.b, f.b));
        session.id = QStringLiteral("stored-linked");
        session.sidebarRepository = f.b;
        QVERIFY(f.journal->upsertSession(session));
        f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get());

        QHash<QString, QJsonObject> listed;
        for (const auto& value :
             f.call("session.list", "normalized-navigation").value("sessions").toArray()) {
            const auto row = value.toObject();
            listed.insert(row.value("session_id").toString(), row);
        }
        const auto legacy = listed.value("legacy-linked");
        QCOMPARE(legacy.value("sidebar_repository_fallback_path").toString(), f.a);
        QCOMPARE(legacy.value("conversation_path").toString(), f.b);
        const auto known = listed.value("stored-linked");
        QCOMPARE(known.value("sidebar_repository_path").toString(), f.a);
        QCOMPARE(known.value("worktree_path").toString(), f.b);
        QCOMPARE(f.journal->conversationSidebarRepository(session), std::optional<QString>{f.b});
    }

    // Other machines group a member by its team's placement, which the host resolves.
    void aTeamWhosePlacementIsGoneIsListedInItsRepository() {
        Fixture f;
        QVERIFY(f.initialize());
        f.host.reset();
        const auto gone = QDir(QFileInfo(f.directory.path()).canonicalFilePath()).filePath("gone");
        teams::Team team;
        team.name = "Moved checkout";
        team.repository = f.b;
        team.sidebarRepository = gone;
        team.members = {{.sessionId = "conversation", .role = teams::role::leader, .name = "Lead"}};
        const auto id =
            f.journal->insertTeam(team.repository, teams::toJson(team), team.memberSessions());
        QVERIFY(id);
        f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get());
        const auto placement = [&](const QString& request) {
            return f.call("session.list", request)
                .value("sessions")
                .toArray()
                .first()
                .toObject()
                .value("sidebar_team_repository_path")
                .toString();
        };
        // A window of another machine reads the same from the team itself.
        const auto shown = [&](const QString& request) {
            return f.call("team.list", request)
                .value("teams")
                .toArray()
                .first()
                .toObject()
                .value("sidebar_repository_shown");
        };
        // The team works in a linked worktree, whose main checkout is the group.
        QCOMPARE(placement("placement-gone"), f.a);
        QCOMPARE(shown("shown-gone").toString(), f.a);
        // Only the listing changed, so the folder takes the team back.
        const auto documents = f.journal->teamDocuments();
        QCOMPARE(documents.size(), 1);
        QCOMPARE(documents.first().value("sidebar_repository").toString(), gone);
        QVERIFY(!documents.first().contains("sidebar_repository_shown"));
        QVERIFY(QDir().mkpath(gone));
        QCOMPARE(placement("placement-back"), gone);
        QVERIFY(shown("shown-back").isUndefined());
    }

    void sidebarPlacementSurvivesExecutionUpdatesAndReopen() {
        QTemporaryDir directory;
        const auto database = directory.filePath("placement.sqlite");
        StoredSession original{"placement", directory.filePath("origin"), "codex", {}, {}, "ready"};
        original.sidebarRepository = directory.filePath("repository");
        {
            LocalJournal journal(database);
            QVERIFY(journal.isOpen());
            QVERIFY(journal.upsertSession(original));
            auto moved = original;
            moved.worktreePath = directory.filePath("another-repository/worktree");
            moved.contextRevision = 2;
            moved.sidebarRepository = directory.filePath("another-repository");
            QVERIFY(journal.upsertSession(moved));
            QVERIFY(journal.recordSessionContext(moved));
            QCOMPARE(journal.conversationPath(moved), original.worktreePath);
            QCOMPARE(journal.conversationSidebarRepository(moved), original.sidebarRepository);
        }
        LocalJournal reopened(database);
        QVERIFY(reopened.isOpen());
        const auto sessions = reopened.readSessions();
        QVERIFY(sessions && sessions->size() == 1);
        QCOMPARE(sessions->first().conversationPath, original.worktreePath);
        QCOMPARE(sessions->first().sidebarRepository, original.sidebarRepository);
        QVERIFY(sessions->first().worktreePath != original.worktreePath);
    }
    void sidebarNoRepositoryIsDistinctFromLegacyUnknown_data() {
        QTest::addColumn<bool>("known");
        QTest::newRow("explicit-no-repository") << true;
        QTest::newRow("legacy-unknown") << false;
    }
    void sidebarNoRepositoryIsDistinctFromLegacyUnknown() {
        QFETCH(bool, known);
        QTemporaryDir directory;
        const auto database = directory.filePath("placement.sqlite");
        {
            LocalJournal journal(database);
            QVERIFY(journal.isOpen());
            StoredSession session{"no-repo", directory.path(), "codex", {}, {}, "ready"};
            if (known)
                session.sidebarRepository = QString{};
            QVERIFY(journal.upsertSession(session));
        }
        LocalJournal reopened(database);
        QVERIFY(reopened.isOpen());
        const auto sessions = reopened.readSessions();
        QVERIFY(sessions && sessions->size() == 1);
        const auto& placement = sessions->first().sidebarRepository;
        QCOMPARE(placement.has_value(), known);
        if (known)
            QVERIFY(placement->isEmpty());
        QCOMPARE(reopened.conversationSidebarRepository(sessions->first()), placement);
    }
    void legacyNavigationSchemaDoesNotInventAnOrigin() {
        QTemporaryDir directory;
        const auto path = directory.filePath("legacy.sqlite");
        const auto connection = QStringLiteral("legacy-sidebar-fixture");
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", connection);
            database.setDatabaseName(path);
            QVERIFY(database.open());
            QSqlQuery query(database);
            QVERIFY(query.exec("CREATE TABLE conversation_navigation (session_id TEXT NOT NULL, "
                               "generation INTEGER NOT NULL, path TEXT NOT NULL, "
                               "PRIMARY KEY(session_id,generation))"));
            query.prepare("INSERT INTO conversation_navigation VALUES ('legacy',1,?)");
            query.addBindValue(directory.filePath("original"));
            QVERIFY(query.exec());
        }
        QSqlDatabase::removeDatabase(connection);
        LocalJournal journal(path);
        QVERIFY(journal.isOpen());
        StoredSession session{"legacy", directory.filePath("execution"), "codex", {}, {}, "ready"};
        session.sidebarRepository = directory.filePath("execution-repository");
        QVERIFY(journal.upsertSession(session));
        QCOMPARE(journal.conversationPath(session), directory.filePath("original"));
        QVERIFY(!journal.conversationSidebarRepository(session));
        const auto sessions = journal.readSessions();
        QVERIFY(sessions && sessions->size() == 1);
        QCOMPARE(sessions->first().conversationPath, directory.filePath("original"));
        QVERIFY(!sessions->first().sidebarRepository);
    }
    void followsExplicitWorkingCheckoutAfterTurn_data() {
        QTest::addColumn<QString>("kind");
        QTest::addColumn<bool>("follows");
        for (const QString& kind :
             {"command", "file", "subdirectory", "failed", "relative", "foreign", "prose"})
            QTest::newRow(qPrintable(kind))
                << kind << (kind == "command" || kind == "file" || kind == "subdirectory");
    }
    void followsExplicitWorkingCheckoutAfterTurn() {
        QFETCH(QString, kind);
        QFETCH(bool, follows);
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.call("session.start_turn", "start", {{"prompt", "hang"}}).value("ok").toBool());
        QTRY_COMPARE(f.journal->sessions().first().state, QString("running"));
        const auto active = f.journal->sessions().first();
        QString cwd = f.b;
        if (kind == "relative")
            cwd = "../feature";
        if (kind == "foreign") {
            cwd = f.directory.filePath("foreign");
            QVERIFY(QDir().mkpath(cwd));
        }
        if (kind == "subdirectory") {
            cwd += "/src";
            QVERIFY(QDir().mkpath(cwd));
        }
        QJsonObject item{{"id", "working-checkout"},
                         {"type", "commandExecution"},
                         {"status", kind == "failed" ? "failed" : "completed"},
                         {"cwd", cwd},
                         {"exitCode", kind == "failed" ? 1 : 0}};
        if (kind == "file") {
            QFile file(f.b + "/result.txt");
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.close();
            item = {{"id", "changed"},
                    {"type", "fileChange"},
                    {"status", "completed"},
                    {"changes", QJsonArray{QJsonObject{{"path", file.fileName()}}}}};
        }
        if (kind == "prose")
            item = {{"id", "answer"}, {"type", "agentMessage"}, {"text", f.b}};
        f.provider->notificationReceived(
            "item/completed",
            {{"threadId", active.threadId}, {"turnId", active.turnId}, {"item", item}});
        QCOMPARE(f.journal->sessions().first().worktreePath, f.a);
        f.provider->notificationReceived(
            "turn/completed",
            {{"threadId", active.threadId},
             {"turn", QJsonObject{{"id", active.turnId}, {"status", "completed"}}}});
        QCOMPARE(f.journal->sessions().first().worktreePath, follows ? f.b : f.a);
        QCOMPARE(f.journal->sessions().first().contextRevision, follows ? 2 : 1);
        QCOMPARE(f.journal->turnContextRevision("conversation", 1, active.turnId), 1);
    }

    // The guidance travels once in the thread's developer instructions. Repeating it in every
    // user message would add another copy to the provider history on each turn.
    void responseGuidanceIsProviderOnly_data() {
        QTest::addColumn<bool>("switched");
        QTest::newRow("original-context") << false;
        QTest::newRow("switched-context") << true;
    }
    void responseGuidanceIsProviderOnly() {
        QFETCH(bool, switched);
        Fixture f;
        QVERIFY(f.initialize());
        if (switched)
            QVERIFY(f.move(f.b, 1, "move-before-guidance")["ok"].toBool());
        QFile executable(scriptSourcePath(f.directory.filePath(fixtureName("fake-codex"))));
        QVERIFY(executable.open(QIODevice::ReadOnly));
        auto source = executable.readAll();
        executable.close();
        source.replace("        text = message['params']['input'][0]['text']",
                       "        text = message['params']['input'][0]['text']\n"
                       "        log('provider-input:' + json.dumps(message['params']['input']))");
        source.replace(
            "    elif method == 'turn/steer' or method == 'turn/interrupt':",
            "    elif method == 'turn/steer' or method == 'turn/interrupt':\n"
            "        log('provider-input:' + json.dumps(message['params'].get('input', [])))");
        QVERIFY(executable.open(QIODevice::WriteOnly | QIODevice::Truncate));
        executable.write(source);
        executable.close();
        const int revision = switched ? 2 : 1;
        QVERIFY(f.call("session.start_turn", "start-guidance",
                       {{"prompt", "hang"}, {"expected_context_revision", revision}})["ok"]
                    .toBool());
        QTRY_COMPARE(f.journal->sessions().first().state, QString("running"));
        QVERIFY(f.call("session.steer", "steer-guidance",
                       {{"prompt", "continue"}, {"expected_context_revision", revision}})["ok"]
                    .toBool());
        QTRY_COMPARE(f.output().count("provider-input:"), 2);
        int setups = 0;
        for (const auto& line : f.output().split('\n')) {
            if (line.startsWith("provider-input:")) {
                const auto input = QJsonDocument::fromJson(line.mid(15)).array();
                const bool hasContext = switched && input.first()["text"] == "hang";
                QCOMPARE(input.size(), hasContext ? 2 : 1);
                QVERIFY(
                    !input.first()["text"].toString().contains("faifocode_response_preferences"));
                if (hasContext) {
                    const auto context = QJsonDocument(
                        QJsonObject{{"context_revision", revision}, {"worktree_path", f.b}});
                    QCOMPARE(input.last()["text"].toString(),
                             QStringLiteral("FaifoCode execution context for this turn: %1. "
                                            "Earlier messages may reference other worktrees. "
                                            "Re-read the target worktree's instructions and files "
                                            "before editing.")
                                 .arg(QString::fromUtf8(context.toJson(QJsonDocument::Compact))));
                }
                continue;
            }
            if (!line.startsWith("setup:"))
                continue;
            ++setups;
            const auto suffix =
                QJsonDocument::fromJson(line.mid(6)).object()["developerInstructions"].toString();
            QCOMPARE(suffix.count("<faifocode_response_preferences>"), 1);
            QVERIFY(suffix.endsWith(faifocode::daemon::responseGuidance()));
            QVERIFY(suffix.contains("'tui' naturally"));
            QVERIFY(suffix.contains("what remains and who acts next"));
            QVERIFY(suffix.contains("without forced flirting"));
            QVERIFY(suffix.contains("requested and carried work"));
            QVERIFY(suffix.contains(
                "Task | Status | Result/evidence or remaining work | Next action and owner"));
            QVERIFY(suffix.contains("After opening, reviewing or merging a PR"));
            QVERIFY(suffix.contains("remove the main checkout"));
            QVERIFY(suffix.contains("remove without --force"));
            QVERIFY(suffix.contains("as your last shell steps"));
            QVERIFY(suffix.contains("resume outstanding work"));
            QVERIFY(suffix.contains("user pauses, cancels or replaces it"));
            QVERIFY(!suffix.contains("After context compaction"));
            QVERIFY(!suffix.contains("absolute worktree path and current branch"));
            QVERIFY(!suffix.contains("flirt-comedy"));
        }
        QVERIFY(setups > 0);
        const auto events =
            QJsonDocument(f.journal->eventsAfter("conversation", 1, 0, 100)).toJson();
        QVERIFY(!events.contains("faifocode_response_preferences"));
        QVERIFY(!events.contains("FaifoCode execution context for this turn"));
        QVERIFY(!events.contains("flirt-comedy"));
        f.provider->stop();
    }

    // ADR 2026-12-21: the thread is told how to treat a new worktree once. Later turns name it
    // in short; anything that may have lost the notice sends it whole again.
    void anUnchangedContextIsNamedInShort() {
        const auto oldInputLog = qgetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT");
        qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
        const auto restoreInputLog = qScopeGuard([oldInputLog] {
            oldInputLog.isNull() ? qunsetenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT")
                                 : qputenv("FAIFOCODE_FAKE_CODEX_LOG_INPUT", oldInputLog);
        });
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.move(f.b, 1, "move")["ok"].toBool());
        int revision = 2;
        int turns = 0;
        // Runs a turn and returns what it was told about its context.
        const auto told = [&](const QString& prompt, const QString& state = "ready") {
            const auto started =
                f.call("session.start_turn", QStringLiteral("turn-%1").arg(++turns),
                       {{"prompt", prompt}, {"expected_context_revision", revision}});
            if (!started["ok"].toBool() ||
                !QTest::qWaitFor([&] { return f.journal->sessions().first().state == state; },
                                 5000))
                return QStringLiteral("no turn");
            QString context;
            for (const auto& line : f.output().split('\n'))
                if (line.startsWith("input:"))
                    for (const auto& block : QJsonDocument::fromJson(line.mid(6)).array())
                        if (block.toObject().value("text").toString().startsWith(
                                "FaifoCode execution context"))
                            context = block.toObject().value("text").toString();
            if (!context.contains(QStringLiteral("\"context_revision\":%1").arg(revision)) ||
                !context.contains(revision == 2 ? f.b : f.a))
                return "wrong context: " + context;
            return context.contains("Re-read the target worktree's instructions") ? "whole"
                   : context.endsWith("(unchanged).")                             ? "short"
                                                                                  : context;
        };
        QCOMPARE(told("one"), "whole");
        QCOMPARE(told("two"), "short");
        QCOMPARE(told("three"), "short");
        // The thread compacted: its notice may be gone.
        QCOMPARE(told("post-turn 1000 native"), "short");
        QCOMPARE(told("four"), "whole");
        QCOMPARE(told("five"), "short");
        // So may it be after the user's own compaction, which carries no notice itself.
        const auto compacted =
            f.call("session.compact", "manual-compact", {{"expected_context_revision", revision}});
        QVERIFY2(compacted["ok"].toBool(), QJsonDocument(compacted).toJson().constData());
        QTRY_VERIFY_WITH_TIMEOUT(f.output().contains("compact:"), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().state, "ready", 5000);
        QCOMPARE(told("after the manual compaction"), "whole");
        QCOMPARE(told("and the next"), "short");
        // A turn that failed may never have carried it.
        QCOMPARE(told("post-turn 1000 failed", "failed"), "short");
        QCOMPARE(told("six"), "whole");
        QCOMPARE(told("seven"), "short");
        // A restart remembers nothing.
        f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get());
        QCOMPARE(told("eight"), "whole");
        QCOMPARE(told("nine"), "short");
        // Another checkout.
        QVERIFY(f.move(f.a, 2, "move-back")["ok"].toBool());
        revision = 3;
        QCOMPARE(told("ten"), "whole");
        QCOMPARE(told("eleven"), "short");
        f.provider->stop();
    }

    void asyncAnswerAfterContextSwitch_data() {
        QTest::addColumn<bool>("completed");
        QTest::newRow("steer-running") << false;
        QTest::newRow("expired-after-completion") << true;
    }

    void asyncAnswerAfterContextSwitch() {
        QFETCH(bool, completed);
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.move(f.b, 1, "move-before-question")["ok"].toBool());
        QFile executable(scriptSourcePath(f.directory.filePath(fixtureName("fake-codex"))));
        QVERIFY(executable.open(QIODevice::ReadOnly));
        QByteArray source = executable.readAll();
        executable.close();
        source.replace(
            "        if text in ('approve', 'approve-started'):",
            "        if text == 'async-fixture':\n"
            "            emit({'method': 'item/completed', 'params': {'threadId': thread_id, "
            "'turnId': turn_id, 'item': {'id': 'async-q', 'type': 'agentMessage', "
            "'delivery': 'async', 'questions': [{'title': 'Which scope?'}]}}})\n" +
                QByteArray(completed ? "            finish(thread_id, turn_id)\n" : "") +
                "            continue\n"
                "        if text in ('approve', 'approve-started'):");
        source.replace("        text = message['params']['input'][0]['text']",
                       "        text = message['params']['input'][0]['text']\n"
                       "        log('input:' + text)");
        source.replace(
            "    elif method == 'turn/steer' or method == 'turn/interrupt':",
            "    elif method == 'turn/steer' or method == 'turn/interrupt':\n"
            "        log('input:' + message['params'].get('input', [{}])[0].get('text', ''))");
        QVERIFY(executable.open(QIODevice::WriteOnly | QIODevice::Truncate));
        executable.write(source);
        executable.close();
        QVERIFY(f.call("session.start_turn", "ask-async",
                       {{"prompt", "async-fixture"}, {"expected_context_revision", 2}})["ok"]
                    .toBool());
        QJsonObject questionData;
        const auto findQuestion = [&] {
            for (const auto& value : f.journal->eventsAfter("conversation", 1, 0, 100)) {
                const auto event = value.toObject();
                if (event["event_type"] == "approval.requested") {
                    questionData = event["payload"].toObject();
                    return true;
                }
            }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(findQuestion(), 3000);
        if (completed)
            QTRY_VERIFY_WITH_TIMEOUT(f.journal->sessions().first().turnId.isEmpty(), 3000);
        const auto question = questionData["questions"].toArray().first().toObject();
        const auto requestId = questionData["request_id"];
        const QJsonObject resolution{
            {"request_id", requestId},
            {"revision", questionData["revision"]},
            {"action", "answer"},
            {"answers", QJsonArray{QJsonObject{{"question_id", question["id"]},
                                               {"question_revision", question["revision"]},
                                               {"option_ids", QJsonArray{}},
                                               {"custom_answer", "keep latest twelve"}}}}};
        const auto result = f.call("question.answer", "answer-async",
                                   {{"request_id", requestId}, {"resolution", resolution}});
        if (completed) {
            QVERIFY(!result["ok"].toBool());
            QCOMPARE(result["error_code"].toString(), QStringLiteral("already_answered"));
            QCoreApplication::processEvents();
            QVERIFY(!f.output().contains("keep latest twelve"));
            QVERIFY(f.journal->sessions().first().turnId.isEmpty());
            QCOMPARE(f.journal->sessions().first().currentTurnSequence, 1);
        } else {
            QVERIFY2(result["ok"].toBool(), QJsonDocument(result).toJson().constData());
            QTRY_VERIFY_WITH_TIMEOUT(f.output().contains("keep latest twelve"), 3000);
        }
    }

    void steeringSendsImageBytesForDesktopAndPhone() {
        Fixture f;
        QVERIFY(f.initialize());
        // Keep a fake turn open and capture the exact provider request, without quota.
        QFile executable(scriptSourcePath(f.directory.filePath(fixtureName("fake-codex"))));
        QVERIFY(executable.open(QIODevice::ReadOnly));
        QByteArray source = executable.readAll();
        executable.close();
        source.replace("elif method == 'turn/steer' or method == 'turn/interrupt':",
                       "elif method == 'turn/steer' or method == 'turn/interrupt':\n"
                       "        log('steer-input:' + json.dumps(message['params']))\n"
                       "        emit({'method': 'item/started', 'params': {'threadId': "
                       "message['params']['threadId'], 'item': {'id': 'echo', 'type': "
                       "'userMessage', 'content': message['params']['input']}}})");
        QVERIFY(executable.open(QIODevice::WriteOnly | QIODevice::Truncate));
        executable.write(source);
        executable.close();
        QVERIFY(f.call("session.start_turn", "start-images", {{"prompt", "ask"}})["ok"].toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!f.journal->sessions().first().turnId.isEmpty(), 3000);
        const QByteArray bytes("\x89PNG\r\n\x1a\nsteering image");
        const QString digest = QString::fromLatin1(
            QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
        QVERIFY(f.journal->beginAttachment("conversation", 1, "photo", 0, "photo.png", "image/png",
                                           bytes.size(), 1, digest));
        QVERIFY(f.journal->appendAttachmentChunk("conversation", 1, "photo", 1, 0, bytes, digest));
        QVERIFY(f.journal->commitAttachment("conversation", 1, "photo", 1));
        QJsonObject phoneResult;
        f.host->handleCommandDeferred(
            request("session.steer", "phone-steer",
                    {{"prompt", "look"}, {"attachment_ids", QJsonArray{"photo"}}}),
            "cloud-control-v2", [&](const QJsonObject& result) { phoneResult = result; });
        QTRY_VERIFY_WITH_TIMEOUT(!phoneResult.isEmpty(), 3000);
        QVERIFY(phoneResult["ok"].toBool());
        const QString path = f.directory.filePath("desktop.png");
        QFile image(path);
        QVERIFY(image.open(QIODevice::WriteOnly));
        image.write(bytes);
        image.close();
        QVERIFY(f.call("session.steer", "desktop-steer",
                       {{"prompt", ""},
                        {"input",
                         QJsonArray{QJsonObject{{"type", "text"}, {"text", ""}},
                                    QJsonObject{{"type", "localImage"}, {"path", path}}}}})["ok"]
                    .toBool());
        QVERIFY(QFile::remove(path));
        QTRY_COMPARE_WITH_TIMEOUT(f.output().count("steer-input:"), 2, 3000);
        for (const auto& event : f.journal->eventsAfter("conversation", 1, 0, 100)) {
            QVERIFY(event.toObject()["payload"].toObject()["item"].toObject()["type"] !=
                    "userMessage");
            if (event.toObject()["event_type"] == "user.message")
                QCOMPARE(event.toObject()["payload"].toObject()["command_id"].toString(),
                         QString("start-images"));
        }
        for (const QByteArray& line : f.output().split('\n')) {
            if (!line.startsWith("steer-input:"))
                continue;
            const QJsonArray input =
                QJsonDocument::fromJson(line.mid(12)).object()["input"].toArray();
            QCOMPARE(input.size(), 2);
            QCOMPARE(input.at(1)["type"].toString(), QString("image"));
            const QString url = input.at(1)["url"].toString();
            QCOMPARE(QByteArray::fromBase64(url.section(',', 1).toLatin1()), bytes);
        }
        f.provider->stop();
    }

    void resourcesStayOnRecordedSourceAcrossRoundTrip() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.journal->recordSessionContext(f.journal->sessions().first()));
        const auto cursor = f.journal->appendEvent(
            "conversation", 1, "item.completed",
            {{"resource_refs",
              QJsonArray{QJsonObject{{"context_revision", 1}, {"path", "source.swift"}}}}});
        QVERIFY(cursor > 0);
        QVERIFY(f.move(f.b, 1, "move-b").value("ok").toBool());
        const auto resolved = f.call("session.resource.resolve", "resolve-b",
                                     {{"event_cursor", cursor}, {"path", "source.swift"}});
        QVERIFY(resolved.value("ok").toBool());
        QCOMPARE(resolved.value("worktree_path").toString(), f.a);
        QCOMPARE(resolved.value("resource_context_revision").toInteger(), 1);
        QVERIFY(f.move(f.a, 2, "move-a").value("ok").toBool());
        QCOMPARE(f.call("session.resource.resolve", "resolve-a",
                        {{"event_cursor", cursor}, {"path", "source.swift"}}),
                 resolved);
        QVERIFY(!f.call("session.resource.resolve", "forged",
                        {{"event_cursor", cursor}, {"path", "other.swift"}})
                     .value("ok")
                     .toBool());
        const auto legacy = f.journal->appendEvent(
            "conversation", 1, "item.completed", {{"item", QJsonObject{{"path", "source.swift"}}}});
        QVERIFY(!f.call("session.resource.resolve", "legacy",
                        {{"event_cursor", legacy}, {"path", "source.swift"}})
                     .value("ok")
                     .toBool());
    }

    void commandReadRequiresCompletedStructuredEvidenceAndTurnReceipt() {
        Fixture f;
        QVERIFY(f.initialize());
        const auto session = f.journal->sessions().first();
        const auto accepted =
            f.journal->appendTurnStart(session, {{"text", "Read"}}, {}, nullptr, f.a);
        QVERIFY(!accepted.isEmpty());
        const auto acceptanceCursor = accepted.first().toObject().value("cursor");
        QVERIFY(f.journal->appendEvent("conversation", 1, "turn.started",
                                       {{"turn_id", "verified"},
                                        {"context_revision", 1},
                                        {"provenance", "turn_context"},
                                        {"source_turn_cursor", acceptanceCursor}}) > 0);
        QVERIFY(f.journal->appendEvent("conversation", 1, "turn.started",
                                       {{"turn_id", "unverified"},
                                        {"context_revision", 1},
                                        {"provenance", "turn_context"}}) > 0);
        const auto note = QDir(f.a).filePath("README.md");
        QFile file(note);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("fixture"), 7);
        file.close();
        const QJsonObject read{{"type", "read"},
                               {"path", "README.md"},
                               {"name", "README.md"},
                               {"command", "cat README.md"}};
        const auto check = [&](const QString& label, const QString& turn, const QJsonValue& actions,
                               const QJsonValue& exit, bool expected,
                               const QString& requested = QString{}) {
            const QJsonObject item{{"type", "commandExecution"}, {"id", label},
                                   {"status", "completed"},      {"cwd", f.a},
                                   {"command", "cat README.md"}, {"aggregatedOutput", note},
                                   {"commandActions", actions},  {"exitCode", exit}};
            const auto cursor = f.journal->appendEvent(
                "conversation", 1, "item.completed",
                {{"context_revision", 1}, {"turn_id", turn}, {"item", item}});
            QVERIFY(cursor > 0);
            const auto reply = f.call(
                "session.resource.resolve", label,
                {{"event_cursor", cursor}, {"path", requested.isEmpty() ? note : requested}});
            if (expected)
                QCOMPARE(reply["worktree_path"].toString(), QFileInfo(f.a).canonicalFilePath());
            else
                QCOMPARE(reply["error_code"].toString(), "resource_context_unknown");
        };
        check("valid-read", "verified", QJsonArray{read}, 0, true);
        const auto actionAt = [&read](const QString& path) {
            auto action = read;
            action.insert("path", path);
            return QJsonArray{action};
        };
        check("dot-read", "verified", actionAt("./README.md"), 0, true, "./README.md");
        check("dotted-request", "verified", actionAt("./README.md"), 0, true, f.a + "/./README.md");
        check("parent-request", "verified", QJsonArray{read}, 0, false, f.a + "/../repo/README.md");
        check("parent-evidence", "verified", actionAt("../repo/./README.md"), 0, false);
        check("duplicate-separator", "verified", actionAt(".//README.md"), 0, false);
        check("terminal-dot", "verified", actionAt("./README.md/."), 0, false);
        const auto other = QDir(f.b).filePath("README.md");
        QFile outside(other);
        QVERIFY(outside.open(QIODevice::WriteOnly));
        QCOMPARE(outside.write("other"), 5);
        outside.close();
        check("outside-unreported", "verified", QJsonArray{read}, 0, false, other);
#if defined(Q_OS_UNIX)
        QVERIFY(QFile::link(note, QDir(f.a).filePath("inside-link.md")));
        QVERIFY(QFile::link(f.b, QDir(f.a).filePath("outside-link")));
        check("symlink-evidence", "verified", actionAt("./inside-link.md"), 0, false);
        check("outside-symlink", "verified", actionAt("outside-link/./README.md"), 0, false, other);
        check("symlink-parent", "verified", actionAt("outside-link/../repo/./README.md"), 0, false);
#endif
        check("missing-receipt", "unverified", QJsonArray{read}, 0, false);
        check("missing-action", "verified", QJsonArray{}, 0, false);
        check("wrong-action", "verified",
              QJsonArray{QJsonObject{{"type", "search"}, {"path", note}}}, 0, false);
        check("malformed-path", "verified", QJsonArray{QJsonObject{{"type", "read"}, {"path", 4}}},
              0, false);
        check("failed-read", "verified", QJsonArray{read}, 1, false);
#if defined(Q_OS_UNIX)
        // A dangling alias at a previously verified path is not a missing regular file.
        QVERIFY(QFile::remove(note));
        QVERIFY(QFile::link(QDir(f.a).filePath("absent.md"), note));
        check("dangling-replacement", "verified", QJsonArray{read}, 0, false);
        check("missing-dir-under-alias", "verified", actionAt("outside-link/./missing/x.md"), 0,
              false, QDir(f.a).filePath("outside-link/missing/x.md"));
#endif
    }

    void fileOutsideTurnWorktreeResolvesOnlyFromRecordedEvent() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.journal->recordSessionContext(f.journal->sessions().first()));
        const auto session = f.journal->sessions().first();
        const auto accepted =
            f.journal->appendTurnStart(session, {{"text", "Read"}}, {}, nullptr, f.a);
        QVERIFY(!accepted.isEmpty());
        QVERIFY(f.journal->appendEvent(
                    "conversation", 1, "turn.started",
                    {{"turn_id", "read-turn"},
                     {"context_revision", 1},
                     {"provenance", "turn_context"},
                     {"source_turn_cursor", accepted.first().toObject().value("cursor")}}) > 0);
        const auto foreign = QFileInfo(f.directory.path()).canonicalFilePath() + "/foreign";
        QVERIFY(QDir().mkpath(foreign));
        for (const auto& root : {f.b, foreign}) {
            const auto path = root + "/source.swift";
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("contents");
            file.close();
            for (const auto& item :
                 {QJsonObject{{"type", "fileChange"},
                              {"status", "completed"},
                              {"changes", QJsonArray{QJsonObject{{"path", path}}}}},
                  QJsonObject{{"type", "dynamicToolCall"},
                              {"status", "completed"},
                              {"tool", "Read"},
                              {"arguments", QJsonObject{{"file_path", path}}}}}) {
                const auto cursor = f.journal->appendEvent(
                    "conversation", 1, "item.completed",
                    {{"context_revision", 1}, {"turn_id", "read-turn"}, {"item", item}});
                const auto result = f.call("session.resource.resolve", "outside",
                                           {{"event_cursor", cursor}, {"path", path}});
                QVERIFY(result.value("ok").toBool());
                QCOMPARE(result.value("worktree_path").toString(), f.a);
                QCOMPARE(result.value("path").toString(), "source.swift");
                QCOMPARE(result.value("external_file").toString(), path);
                QVERIFY(!f.call("session.resource.resolve", "forged",
                                {{"event_cursor", cursor}, {"path", root + "/secret.txt"}})
                             .value("ok")
                             .toBool());
            }
        }
        QCOMPARE(f.journal->sessions().first().worktreePath, f.a);
    }

    void fileUnderMacTemporaryDirectoryAliasUsesCanonicalEvidence_data() {
        QTest::addColumn<QString>("root");
        QTest::newRow("tmp") << QStringLiteral("/tmp");
        QTest::newRow("temp-dir") << QDir::tempPath();
    }

    void fileUnderMacTemporaryDirectoryAliasUsesCanonicalEvidence() {
#ifndef Q_OS_MACOS
        QSKIP("macOS system aliases only");
#endif
        QFETCH(QString, root);
        if (root.startsWith("/private/var/"))
            root.remove(0, QStringLiteral("/private").size());
        if (!root.startsWith("/var/") && root != "/tmp")
            QSKIP("The test environment does not use a stock macOS temporary directory");
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.journal->recordSessionContext(f.journal->sessions().first()));
        QTemporaryDir outside(QDir(root).filePath("kp-recorded-XXXXXX"));
        QVERIFY(outside.isValid());
        const auto path = outside.filePath("notes.txt");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("preview\n"), 8);
        file.close();
        const auto canonical = QFileInfo(path).canonicalFilePath();
        QVERIFY(!canonical.isEmpty());
        QVERIFY(canonical != path);
        const QJsonObject item{{"type", "fileChange"},
                               {"status", "completed"},
                               {"changes", QJsonArray{QJsonObject{{"path", path}}}}};
        const auto cursor = f.journal->appendEvent("conversation", 1, "item.completed",
                                                   {{"context_revision", 1}, {"item", item}});
        QVERIFY(cursor > 0);
        for (const auto& requested : {path, canonical}) {
            const auto result = f.call("session.resource.resolve", "aliased-resource",
                                       {{"event_cursor", cursor}, {"path", requested}});
            QCOMPARE(result.value("external_file").toString(), canonical);
        }
        // The indexed selector must not grant a new symlink target.
        const auto replacement = outside.filePath("different.txt");
        QFile other(replacement);
        QVERIFY(other.open(QIODevice::WriteOnly));
        QCOMPARE(other.write("different\n"), 10);
        other.close();
        QVERIFY(file.remove());
        QVERIFY(QFile::link(replacement, path));
        const auto replaced = f.call("session.resource.resolve", "replaced-resource",
                                     {{"event_cursor", cursor}, {"path", path}});
        QVERIFY(!replaced.value("ok").toBool());
        QVERIFY(!replaced.contains("external_file"));
    }

    void recordedPathsUpgradeFromHistoryWithoutGrantingForkInheritedFiles() {
        Fixture f;
        QVERIFY(f.initialize());
        const auto path = QFileInfo(f.directory.path()).canonicalFilePath() + "/retained.txt";
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        auto fork = f.journal->sessions().first();
        fork.id = "legacy-fork";
        QVERIFY(f.journal->upsertSession(fork));
        const QJsonObject read{
            {"item", QJsonObject{{"type", "dynamicToolCall"},
                                 {"tool", "Read"},
                                 {"status", "completed"},
                                 {"arguments", QJsonObject{{"file_path", path}}}}}};
        QVERIFY(f.journal->appendEvent("conversation", 1, "item.completed", read) > 0);
        QVERIFY(f.journal->appendEvent(fork.id, 1, "item.completed", read) > 0);
        QVERIFY(f.journal->appendEvent(fork.id, 1, "session.forked", {}) > 0);
        f.host.reset();
        f.journal.reset();
        const auto databasePath = f.directory.filePath("journal.sqlite");
        const auto connection = QStringLiteral("legacy-recorded-file-fixture");
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", connection);
            database.setDatabaseName(databasePath);
            QVERIFY(database.open());
            QSqlQuery query(database);
            QVERIFY(query.exec("DROP TABLE recorded_file_access"));
        }
        QSqlDatabase::removeDatabase(connection);
        f.journal = std::make_unique<LocalJournal>(databasePath);
        QVERIFY2(f.journal->isOpen(), qPrintable(f.journal->errorString()));
        QVERIFY(f.journal->recordsCompletedFileAccess("conversation", 1, path));
        QVERIFY(!f.journal->recordsCompletedFileAccess(fork.id, 1, path));
        QVERIFY(f.journal->appendEvent(fork.id, 1, "item.completed", read) > 0);
        QVERIFY(f.journal->recordsCompletedFileAccess(fork.id, 1, path));
    }

    void canonicalProviderLinksUseAcceptedContext_data() {
        QTest::addColumn<QString>("provider");
        QTest::newRow("Claude") << QString("claude");
        QTest::newRow("Cursor") << QString("cursor");
    }

    void canonicalProviderLinksUseAcceptedContext() {
        QFETCH(QString, provider);
        Fixture f;
        QVERIFY(f.initialize());
        f.host.reset();
        auto session = f.journal->sessions().first();
        session.adapter = provider;
        QVERIFY(f.journal->upsertSession(session));
        QFile file(QDir(f.a).filePath("README.md"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("source"), 6);
        file.close();
        const auto executable = f.directory.filePath(fixtureName("canonical-provider"));
        const bool claude = provider == "claude";
        QVERIFY(claude ? writeFakeClaude(executable, f.log) : writeFakeCursor(executable, f.log));
        ClaudeAdapter claudeAdapter(executable);
        CursorAdapter cursorAdapter(executable);
        const auto restartHost = [&] {
            f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get(),
                                                   claude ? &claudeAdapter : nullptr,
                                                   claude ? nullptr : &cursorAdapter);
        };
        restartHost();
        QSignalSpy events(f.host.get(), &SessionHost::eventReady);
        QVERIFY(
            f.call("session.start_turn", "canonical-link-turn", {{"prompt", "fixture-file-link"}})
                .value("ok")
                .toBool());
        const auto completed = [&]() -> QJsonObject {
            for (const auto& arguments : events) {
                const auto event = arguments.first().toJsonObject();
                if (event.value("event_type") == "item.completed" &&
                    event.value("payload").toObject().value("item").toObject().value("text") ==
                        "[File](./README.md:2)")
                    return event;
            }
            return {};
        };
        QTRY_VERIFY(!completed().isEmpty());
        QTRY_COMPARE(f.journal->sessions().first().state, QString("ready"));
        const auto event = completed();
        QCOMPARE(event.value("payload").toObject().value("context_revision").toInteger(), 1);
        const QJsonObject input{{"event_cursor", event.value("cursor")}, {"path", "README.md"}};
        const auto resolved = f.call("session.resource.resolve", "canonical-link-live", input);
        QVERIFY2(resolved.value("ok").toBool(),
                 qPrintable(resolved.value("error_message").toString()));
        QCOMPARE(resolved.value("worktree_path").toString(), f.a);
        if (claude)
            QVERIFY(f.move(f.b, 1, "canonical-link-switch").value("ok").toBool());
        f.host.reset();
        restartHost();
        QCOMPARE(f.call("session.resource.resolve", "canonical-link-replay", input), resolved);
        f.host.reset();
    }

    void transcriptResourceRefusesReplacementAtSamePath() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.move(f.b, 1, "move-to-source").value("ok").toBool());
        const auto writeNote = [](const QString& root, const QByteArray& text) {
            QFile note(QDir(root).filePath("README.md"));
            return note.open(QIODevice::WriteOnly) && note.write(text) == text.size();
        };
        QVERIFY(writeNote(f.b, "original"));
        const auto textCursor = f.journal->appendEvent(
            "conversation", 1, "item.completed",
            {{"context_revision", 2},
             {"item", QJsonObject{{"type", "agentMessage"}, {"text", "[Note](README.md)"}}}});
        const auto refCursor = f.journal->appendEvent(
            "conversation", 1, "item.completed",
            {{"resource_refs",
              QJsonArray{QJsonObject{{"context_revision", 2}, {"path", "README.md"}}}}});
        QVERIFY(textCursor > 0 && refCursor > 0);
        QVERIFY(f.move(f.a, 2, "move-away-from-source").value("ok").toBool());
        for (const auto cursor : {textCursor, refCursor})
            QVERIFY(f.call("session.resource.resolve", QString("before-%1").arg(cursor),
                           {{"event_cursor", cursor}, {"path", "README.md"}})["ok"]
                        .toBool());
        const auto parked = f.directory.filePath("parked");
        QVERIFY(git(f.a, {"worktree", "move", f.b, parked}));
        QVERIFY(git(f.a, {"worktree", "add", "-b", "replacement", f.b}));
        QVERIFY(writeNote(f.b, "replacement"));
        f.host.reset();
        f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get());
        for (const auto cursor : {textCursor, refCursor})
            QCOMPARE(f.call("session.resource.resolve", QString("replacement-%1").arg(cursor),
                            {{"event_cursor", cursor}, {"path", "README.md"}})["error_code"]
                         .toString(),
                     "resource_context_unknown");
    }

    void legacyCheckoutIdentityOnlyVerifiesNewTurns_data() {
        QTest::addColumn<int>("revision");
        QTest::newRow("original") << 1;
        QTest::newRow("already-switched") << 2;
    }

    void legacyCheckoutIdentityOnlyVerifiesNewTurns() {
        QFETCH(int, revision);
        Fixture f;
        QVERIFY(f.initialize());
        if (revision == 2)
            QVERIFY(f.move(f.b, 1, "legacy-switch").value("ok").toBool());
        const auto root = revision == 1 ? f.a : f.b;
        const QJsonObject item{{"type", "agentMessage"}, {"text", "[Note](README.md)"}};
        const QJsonArray refs{QJsonObject{{"context_revision", revision}, {"path", "README.md"}}};
        const auto oldTurn = f.journal->appendEvent("conversation", 1, "turn.started",
                                                    {{"turn_id", "legacy-turn"},
                                                     {"context_revision", revision},
                                                     {"provenance", "turn_context"}});
        QVERIFY(oldTurn > 0);
        const auto unstamped = f.journal->appendEvent("conversation", 1, "item.completed",
                                                      {{"provider", "claude"}, {"item", item}});
        const auto stamped = f.journal->appendEvent(
            "conversation", 1, "item.completed",
            {{"turn_id", "legacy-turn"}, {"context_revision", revision}, {"item", item}});
        const auto oldRef =
            f.journal->appendEvent("conversation", 1, "item.completed", {{"resource_refs", refs}});
        QVERIFY(unstamped > 0 && stamped > 0 && oldRef > 0);

        f.host.reset();
        f.journal.reset();
        const QString connection = "transcript-legacy-context-fixture";
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", connection);
            database.setDatabaseName(f.directory.filePath("journal.sqlite"));
            QVERIFY(database.open());
            QSqlQuery query(database);
            QVERIFY(query.exec("ALTER TABLE session_contexts DROP COLUMN identity_from_cursor"));
            QVERIFY(query.exec("ALTER TABLE session_contexts DROP COLUMN checkout_identity"));
        }
        QSqlDatabase::removeDatabase(connection);

        // A different checkout now occupies the exact path retained in the upgraded journal.
        QVERIFY(QDir().rename(root, f.directory.filePath("parked")));
        QVERIFY(QDir().mkpath(root));
        QVERIFY(git(root, {"init", "-b", "replacement"}));
        QFile note(QDir(root).filePath("README.md"));
        QVERIFY(note.open(QIODevice::WriteOnly));
        QCOMPARE(note.write("replacement"), 11);
        note.close();
        const auto restart = [&] {
            f.host.reset();
            f.journal.reset();
            f.journal = std::make_unique<LocalJournal>(f.directory.filePath("journal.sqlite"));
            f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get());
        };
        restart();
        QVERIFY(f.journal->isOpen());
        const auto resolve = [&](qint64 cursor, const QString& prefix) {
            return f.call("session.resource.resolve", prefix + QString::number(cursor),
                          {{"event_cursor", cursor}, {"path", "README.md"}});
        };
        for (const auto cursor : {unstamped, stamped, oldRef})
            QCOMPARE(resolve(cursor, "before-")["error_code"].toString(),
                     "resource_context_unknown");

        const auto contexts = f.journal->sessionContexts("conversation", 1);
        const auto session = f.journal->sessions().first();
        QCOMPARE(session.contextRevision, revision);
        QVERIFY(!f.journal->appendTurnStart(session, {{"text", "read the note"}}, {}).isEmpty());
        QCOMPARE(f.journal->sessionContexts("conversation", 1), contexts);
        QVERIFY(f.journal->appendEvent("conversation", 1, "turn.started",
                                       {{"turn_id", "new-turn"},
                                        {"context_revision", revision},
                                        {"provenance", "turn_context"}}) > 0);
        const auto current = f.journal->appendEvent(
            "conversation", 1, "item.completed",
            {{"turn_id", "new-turn"}, {"context_revision", revision}, {"item", item}});
        const auto currentRef =
            f.journal->appendEvent("conversation", 1, "item.completed",
                                   {{"turn_id", "new-turn"}, {"resource_refs", refs}});
        const auto late = f.journal->appendEvent("conversation", 1, "item.completed",
                                                 {{"turn_id", "legacy-turn"},
                                                  {"context_revision", revision},
                                                  {"item", item},
                                                  {"resource_refs", refs}});
        QVERIFY(current > 0 && currentRef > 0 && late > 0);
        for (const auto cursor : {current, currentRef})
            QCOMPARE(resolve(cursor, "new-")["worktree_path"].toString(), root);
        restart();
        for (const auto cursor : {unstamped, stamped, oldRef, late})
            QCOMPARE(resolve(cursor, "replayed-old-")["error_code"].toString(),
                     "resource_context_unknown");
        for (const auto cursor : {current, currentRef})
            QCOMPARE(resolve(cursor, "replayed-new-")["worktree_path"].toString(), root);
    }

    void longMarkdownKeepsReferenceDefinitionsAndFileLinks_data() {
        QTest::addColumn<bool>("split");
        QTest::newRow("inline") << false;
        QTest::newRow("codex-chunked") << true;
    }

    void longMarkdownKeepsReferenceDefinitionsAndFileLinks() {
        QFETCH(bool, split);
        Fixture f;
        QVERIFY(f.initialize());
        QFile note(QDir(f.a).filePath("README.md"));
        QVERIFY(note.open(QIODevice::WriteOnly));
        QCOMPARE(note.write("original"), 8);
        note.close();
        const auto text = QString(140 * 1024, u'x') + "\n\n[Note][long-link]\n\n"
                                                      "[long-link]: README.md";
        QJsonObject payload{
            {"context_revision", 1},
            {"item", QJsonObject{{"id", "long-note"}, {"type", "agentMessage"}, {"text", text}}}};
        if (split)
            payload.insert("text", text);
        const auto cursor = f.journal->appendEvent("conversation", 1, "item.completed", payload);
        QVERIFY(cursor > 0);
        const auto event = f.journal->compactedEventsAfter("conversation", 1, cursor - 1, 1)
                               .events.first()
                               .toObject();
        QCOMPARE(event.value("payload").toObject().contains("large_event"), split);
        const QJsonObject input{{"event_cursor", cursor}, {"path", "README.md"}};
        const auto reply = f.call("session.resource.resolve", "resolve-long-link", input);
        QVERIFY2(reply["ok"].toBool(), qPrintable(reply["error_message"].toString()));
        QCOMPARE(reply["worktree_path"].toString(), f.a);
        f.host.reset();
        f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get());
        QCOMPARE(f.call("session.resource.resolve", "resolve-long-replay", input), reply);
        if (split) {
            const QString connection = "transcript-chunk-loss-fixture";
            {
                auto database = QSqlDatabase::addDatabase("QSQLITE", connection);
                database.setDatabaseName(f.directory.filePath("journal.sqlite"));
                QVERIFY(database.open());
                QSqlQuery query(database);
                QVERIFY(query.exec("DELETE FROM large_event_payload_chunks WHERE chunk_offset=0"));
            }
            QSqlDatabase::removeDatabase(connection);
            QCOMPARE(
                f.call("session.resource.resolve", "resolve-missing-fragment", input)["error_code"]
                    .toString(),
                "resource_context_unknown");
        }
    }

    void aReplyLinkGrantsOnlyTheLinkedFileAndNoCredentials() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.journal->recordSessionContext(f.journal->sessions().first()));
        const auto write = [](const QString& path) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write("x") == 1;
        };
        const auto report = f.b + "/report.md";
        const auto unlinked = f.b + "/other.md";
        const auto secret = f.b + "/.env";
        QVERIFY(write(report) && write(unlinked) && write(secret));
        const auto text = QString("[Report](%1) and [Env](%2)").arg(report, secret);
        const auto reply = [&](const QString& eventType) {
            return f.journal->appendEvent(
                "conversation", 1, eventType,
                {{"context_revision", 1},
                 {"item", QJsonObject{{"type", "agentMessage"}, {"text", text}}}});
        };
        const auto resolves = [&](qint64 cursor, const QString& path) {
            return f
                .call("session.resource.resolve", "link",
                      {{"event_cursor", cursor}, {"path", path}})
                .value("ok")
                .toBool();
        };
        const auto completed = reply("item.completed");
        QVERIFY(resolves(completed, report));
        QVERIFY(!resolves(completed, unlinked));
        QVERIFY(!resolves(completed, secret));
        // A reply still streaming has not said where it points yet.
        QVERIFY(!resolves(reply("item.updated"), report));
    }

    void markdownLinksResolveRecordedCheckoutAfterSwitch() {
        Fixture f;
        QVERIFY(f.initialize());
        QFile local(QDir(f.a).filePath("README.md"));
        QVERIFY(local.open(QIODevice::WriteOnly));
        local.write("local report");
        local.close();
        QVERIFY(f.journal->recordSessionContext(f.journal->sessions().first()));
        const auto foreignPath = f.b + "/report with spaces.md";
        QFile file(foreignPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("report");
        file.close();
        const auto encoded = QString::fromUtf8(QUrl::toPercentEncoding(foreignPath, "/"));
        const auto text = QString("[Report](<%1:42>)\n[JSON](README.md:7)\n[Web](https://"
                                  "example.test/x)\n[Private](.git/config)")
                              .arg(encoded);
        const auto cursor = f.journal->appendEvent(
            "conversation", 1, "item.completed",
            {{"context_revision", 1},
             {"resource_provenance", "unknown"},
             {"item", QJsonObject{{"type", "agentMessage"}, {"text", text}}}});
        // The reply's own link grants that one file, read-only, before any tool touched it.
        const auto replyOnly = f.call("session.resource.resolve", "reply-only",
                                      {{"event_cursor", cursor}, {"path", foreignPath}});
        QVERIFY2(replyOnly.value("ok").toBool(), qPrintable(replyOnly["error_message"].toString()));
        QCOMPARE(replyOnly.value("external_file").toString(), foreignPath);
        QVERIFY(f.journal->appendEvent(
                    "conversation", 1, "item.completed",
                    {{"item", QJsonObject{{"type", "fileChange"},
                                          {"status", "completed"},
                                          {"changes",
                                           QJsonArray{QJsonObject{{"path", foreignPath}}}}}}}) > 0);
        QVERIFY(f.move(f.b, 1, "switch-for-link").value("ok").toBool());
        const auto resolved = f.call("session.resource.resolve", "reply-link",
                                     {{"event_cursor", cursor}, {"path", foreignPath}});
        QVERIFY(resolved.value("ok").toBool());
        QCOMPARE(resolved.value("worktree_path").toString(), f.a);
        QCOMPARE(resolved.value("external_file").toString(), foreignPath);
        QCOMPARE(resolved.value("path").toString(), "report with spaces.md");
        const auto relative = f.call("session.resource.resolve", "relative-link",
                                     {{"event_cursor", cursor}, {"path", "README.md"}});
        QVERIFY(relative.value("ok").toBool());
        QCOMPARE(relative.value("worktree_path").toString(), f.a);
        // A path the reply never linked still opens from the checkout the event ran in.
        QFile unlinked(QDir(f.a).filePath("docs/notes.md"));
        QVERIFY(QDir().mkpath(QDir(f.a).filePath("docs")) && unlinked.open(QIODevice::WriteOnly));
        unlinked.write("notes");
        unlinked.close();
        const auto named = f.call("session.resource.resolve", "unlinked",
                                  {{"event_cursor", cursor}, {"path", "docs/./notes.md"}});
        QVERIFY2(named.value("ok").toBool(), qPrintable(named["error_message"].toString()));
        QCOMPARE(named.value("worktree_path").toString(), f.a);
        QCOMPARE(named.value("path").toString(), "docs/notes.md");
        QCOMPARE(f.call("session.resource.resolve", "unlinked-missing",
                        {{"event_cursor", cursor}, {"path", "docs/absent.md"}})["error_code"]
                     .toString(),
                 "resource_not_found");
        for (const auto& escape : {"../feature/README.md", "docs", "."})
            QVERIFY(!f.call("session.resource.resolve", "unlinked-escape",
                            {{"event_cursor", cursor}, {"path", escape}})
                         .value("ok")
                         .toBool());
#if defined(Q_OS_UNIX)
        QVERIFY(QFile::link(f.b, QDir(f.a).filePath("feature-link")));
        QVERIFY(!f.call("session.resource.resolve", "unlinked-alias",
                        {{"event_cursor", cursor}, {"path", "feature-link/report with spaces.md"}})
                     .value("ok")
                     .toBool());
#endif
        QVERIFY(!f.call("session.resource.resolve", "git-private",
                        {{"event_cursor", cursor}, {"path", ".git/config"}})
                     .value("ok")
                     .toBool());
        QVERIFY(f.move(f.a, 2, "switch-back-link").value("ok").toBool());
        QCOMPARE(f.call("session.resource.resolve", "reply-again",
                        {{"event_cursor", cursor}, {"path", foreignPath}}),
                 resolved);
        const auto legacy = f.journal->appendEvent(
            "conversation", 1, "item.completed",
            {{"item", QJsonObject{{"type", "agentMessage"}, {"text", text}}}});
        QVERIFY(!f.call("session.resource.resolve", "unknown-context",
                        {{"event_cursor", legacy}, {"path", foreignPath}})
                     .value("ok")
                     .toBool());
    }

    void recordedActivityIsScopedDurableAndRankedBeforePaging() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.journal->touchedWorktreePaths("conversation", 1).isEmpty());
        QVERIFY(f.move(f.b, 1, "select-only").value("ok").toBool());
        QVERIFY(f.journal->touchedWorktreePaths("conversation", 1).isEmpty());
        QVERIFY(f.move(f.a, 2, "back").value("ok").toBool());
        QVERIFY(f.call("session.start_turn", "start",
                       {{"prompt", "hello"}, {"expected_context_revision", 3}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().state, "ready", 5000);
        QVERIFY(f.journal->touchedWorktreePaths("conversation", 1).contains(f.a));
        QVERIFY(!f.journal->touchedWorktreePaths("conversation", 1).contains(f.b));
        const auto thread = f.journal->sessions().first().threadId;
        f.provider->notificationReceived("item/completed",
                                         {{"threadId", thread},
                                          {"turnId", "turn-1"},
                                          {"item", QJsonObject{{"id", "command-cross-root"},
                                                               {"type", "commandExecution"},
                                                               {"cwd", f.b},
                                                               {"command", "pwd"}}}});
        QVERIFY(f.journal->touchedWorktreePaths("conversation", 1).contains(f.b));
        QVERIFY(f.journal->touchedWorktreePaths("other-conversation", 1).isEmpty());
        QVERIFY(f.journal->touchedWorktreePaths("conversation", 2).isEmpty());
        const auto page =
            f.call("session.worktrees", "search", {{"query", "feature"}, {"limit", 1}});
        QCOMPARE(page.value("total").toInt(), 1);
        QVERIFY(
            page.value("worktrees").toArray().first().toObject().value("model_touched").toBool());
        QCOMPARE(f.call("session.worktrees", "empty-page", {{"offset", 2}, {"limit", 1}})
                     .value("worktrees")
                     .toArray()
                     .size(),
                 0);
        f.host.reset();
        f.journal.reset();
        f.journal = std::make_unique<LocalJournal>(f.directory.filePath("journal.sqlite"));
        QVERIFY(f.journal->touchedWorktreePaths("conversation", 1).contains(f.b));
    }

    void discoversAndSwitchesRepositoryWithRevisionFence() {
        Fixture f;
        QVERIFY(f.initialize());
        const auto list = f.call("session.worktrees", "list");
        QCOMPARE(list.value("worktrees").toArray().size(), 2);
        QCOMPARE(list.value("context_revision").toInteger(), 1);
        QCOMPARE(f.journal->sessions().first().worktreePath, f.a);
        const auto foreign = f.directory.filePath("foreign");
        QVERIFY(QDir().mkpath(foreign));
        QVERIFY(git(foreign, {"init", "-b", "main"}));
        QVERIFY(f.move(foreign, 1, "foreign").value("ok").toBool());
        QCOMPARE(f.journal->sessions().first().worktreePath,
                 QFileInfo(foreign).canonicalFilePath());
        QVERIFY(f.move(f.a, 2, "back").value("ok").toBool());
        QVERIFY(QDir().mkpath(f.b + "/child"));
        QCOMPARE(f.move(f.b + "/child", 3, "child").value("error_code").toString(),
                 "invalid_worktree");
        QCOMPARE(f.move(f.b + "/missing", 3, "missing").value("error_code").toString(),
                 "invalid_worktree");
        QVERIFY(f.move(f.b, 3, "switch").value("ok").toBool());
        QCOMPARE(f.move(f.a, 1, "stale").value("error_code").toString(), "stale_context");
        QCOMPARE(f.journal->sessions().first().worktreePath, f.b);
    }

    // A deferred listing runs git off the event loop and answers like the direct one; when the
    // conversation moves meanwhile it answers for where the conversation is now.
    void listsWorktreesOffTheEventLoop() {
        Fixture f;
        QVERIFY(f.initialize());
        const auto direct = f.call("session.worktrees", "direct");
        QVERIFY(direct.value("ok").toBool());
        QJsonObject deferred;
        f.host->handleCommandDeferred(request("session.worktrees", "deferred"),
                                      "isolated-context-test",
                                      [&](const QJsonObject& result) { deferred = result; });
        QVERIFY(deferred.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!deferred.isEmpty(), 5000);
        QCOMPARE(deferred.value("worktrees"), direct.value("worktrees"));
        QCOMPARE(deferred.value("repository_path"), direct.value("repository_path"));
        QCOMPARE(deferred.value("current_branch").toString(), QStringLiteral("main"));

        QJsonObject moved;
        f.host->handleCommandDeferred(request("session.worktrees", "moved"),
                                      "isolated-context-test",
                                      [&](const QJsonObject& result) { moved = result; });
        QVERIFY(f.move(f.b, 1, "switch").value("ok").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!moved.isEmpty(), 5000);
        QVERIFY(moved.value("ok").toBool());
        QCOMPARE(moved.value("worktree_path").toString(), f.b);
        QCOMPARE(moved.value("current_branch").toString(), QStringLiteral("feature"));
    }

#if !defined(Q_OS_WIN) // The stand-in for git is a shell script.
    // The folder becomes a link to another repository after it was identified and before its
    // worktrees are listed. Recording that list would refuse the other one's conversations.
    void aFolderReplacedWhileItIsListedEnrolsNothing() {
        Fixture f;
        QVERIFY(f.initialize());
        const QString other = QFileInfo(f.directory.path()).canonicalFilePath() + "/other";
        QVERIFY(QDir().mkpath(other));
        QVERIFY(git(other, {"init", "-b", "main"}));
        const QString away = f.a + "-away";
        const QString armed = f.directory.filePath("armed");
        const QString bin = f.directory.filePath("bin");
        QVERIFY(QDir().mkpath(bin));
        QFile script(bin + "/git");
        QVERIFY(script.open(QIODevice::WriteOnly));
        script.write(QStringLiteral("#!/bin/sh\n"
                                    "if [ \"$1 $2\" = 'worktree list' ] && [ -e '%1' ]; then\n"
                                    "  rm '%1' && mv '%2' '%3' && ln -s '%4' '%2' && cd '%2'\n"
                                    "fi\n"
                                    "exec '%5' \"$@\"\n")
                         .arg(armed, f.a, away, other, QStandardPaths::findExecutable("git"))
                         .toUtf8());
        script.close();
        QVERIFY(script.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                      QFileDevice::ExeOwner));
        const QByteArray path = qgetenv("PATH");
        const auto restore = qScopeGuard([path] { qputenv("PATH", path); });
        qputenv("PATH", QFile::encodeName(bin) + ':' + path);

        QFile arm(armed);
        QVERIFY(arm.open(QIODevice::WriteOnly));
        arm.close();
        const auto replaced = f.call("session.worktrees", "replaced");
        QVERIFY(!QFile::exists(armed));
        QCOMPARE(replaced.value("error_code").toString(), QString("worktree_unavailable"));
        QVERIFY(!f.journal->worktreeRepositories().contains(other));

        QVERIFY(QFile::remove(f.a));
        QVERIFY(QDir().rename(away, f.a));
        QVERIFY(f.call("session.worktrees", "back").value("ok").toBool());
    }
#endif

    // ADR 0105: the desktop picker lists another repository's worktrees before choosing one.
    void listsAnotherRepositoryWithoutSwitchingOrEnrollingIt() {
        Fixture f;
        QVERIFY(f.initialize());
        auto foreign = f.directory.filePath("foreign");
        const auto foreignFeature = f.directory.filePath("foreign-feature");
        QVERIFY(QDir().mkpath(foreign));
        QVERIFY(git(foreign, {"init", "-b", "main"}));
        QVERIFY(git(foreign,
                    {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                     "commit.gpgsign=false", "commit", "--allow-empty", "-m", "fixture"}));
        QVERIFY(git(foreign, {"worktree", "add", "-b", "pilot", foreignFeature}));
        foreign = QFileInfo(foreign).canonicalFilePath();

        const auto page = f.call("session.worktrees", "foreign", {{"repository_path", foreign}});
        QVERIFY(page.value("ok").toBool());
        QCOMPARE(page.value("repository_path").toString(), foreign);
        const auto entries = page.value("worktrees").toArray();
        QCOMPARE(entries.size(), 2);
        int mains = 0;
        for (const auto& value : entries) {
            const auto entry = value.toObject();
            if (entry.value("main").toBool()) {
                ++mains;
                QCOMPARE(entry.value("worktree_path").toString(), foreign);
                QCOMPARE(entry.value("branch").toString(), QStringLiteral("main"));
            }
        }
        QCOMPARE(mains, 1);
        // Listing switches nothing and does not enrol the repository.
        QCOMPARE(page.value("worktree_path").toString(), f.a);
        QCOMPARE(page.value("context_revision").toInteger(), 1);
        QCOMPARE(f.journal->sessions().first().worktreePath, f.a);
        QVERIFY(!page.value("repositories").toArray().contains(foreign));
        const auto own = f.call("session.worktrees", "own");
        QCOMPARE(own.value("repository_path").toString(), f.a);
        QVERIFY(!own.value("repositories").toArray().contains(foreign));

        const auto plain = f.directory.filePath("plain");
        QVERIFY(QDir().mkpath(plain));
        QCOMPARE(f.call("session.worktrees", "plain", {{"repository_path", plain}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_repository"));
        QCOMPARE(f.call("session.worktrees", "missing",
                        {{"repository_path", f.directory.filePath("missing")}})
                     .value("error_code")
                     .toString(),
                 QStringLiteral("invalid_repository"));

        // Choosing one of the listed worktrees switches as before.
        QVERIFY(
            f.move(QFileInfo(foreignFeature).canonicalFilePath(), 1, "use").value("ok").toBool());
        QCOMPARE(f.journal->sessions().first().worktreePath,
                 QFileInfo(foreignFeature).canonicalFilePath());
    }
    void movedCheckoutKeepsItsRecordedRepositoryWhenTheOldPathIsReused() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.move(f.b, 1, "switch").value("ok").toBool());
        QCOMPARE(f.journal->worktreeRepositories().value(f.b), f.a);
        const QString moved = f.directory.filePath("moved-feature");
        QVERIFY(git(f.a, {"worktree", "move", f.b, moved}));

        QVERIFY(QDir().mkpath(f.b));
        QVERIFY(git(f.b, {"init", "-b", "unrelated"}));
        QVERIFY(
            git(f.b, {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                      "commit.gpgsign=false", "commit", "--allow-empty", "-m", "foreign"}));
        const auto page = f.call("session.worktrees", "after-move");
        QVERIFY(page.value("ok").toBool());
        QCOMPARE(page.value("repository_path").toString(), f.a);
        QCOMPARE(page.value("worktree_path").toString(), f.b);
        QVERIFY(page.value("current_branch").toString().isEmpty());
        QJsonObject deferred;
        f.host->handleCommandDeferred(request("session.worktrees", "after-move-deferred"),
                                      "isolated-context-test",
                                      [&](const QJsonObject& result) { deferred = result; });
        QTRY_VERIFY_WITH_TIMEOUT(!deferred.isEmpty(), 5000);
        QCOMPARE(deferred.value("repository_path"), page.value("repository_path"));
        QCOMPARE(deferred.value("worktrees"), page.value("worktrees"));
        const auto entries = page.value("worktrees").toArray();
        QCOMPARE(entries.size(), 2);
        for (const auto& value : entries)
            QVERIFY(value.toObject().value("worktree_path").toString() != f.b);
        QCOMPARE(f.journal->sessions().first().worktreePath, f.b);
        QVERIFY(f.call("session.start_turn", "after-reuse",
                       {{"prompt", "hello"}, {"expected_context_revision", 2}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().state, "ready", 5000);
        const auto encodedPath = [](const QString& path) {
            const auto json = QJsonDocument(QJsonArray{path}).toJson(QJsonDocument::Compact);
            return json.mid(1, json.size() - 2);
        };
        QVERIFY(f.output().contains("cwd:" + encodedPath(f.a)));
        QVERIFY(!f.output().contains("cwd:" + encodedPath(f.b)));
    }

    // #405 review: with the conversation's checkout gone, browsing a repository that holds
    // the daemon's working directory still does not enrol it.
    void browsingWithAMissingCheckoutDoesNotEnrol() {
        Fixture f;
        QVERIFY(f.initialize());
        auto foreign = f.directory.filePath("foreign");
        QVERIFY(QDir().mkpath(foreign));
        QVERIFY(git(foreign, {"init", "-b", "main"}));
        QVERIFY(git(foreign,
                    {"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
                     "commit.gpgsign=false", "commit", "--allow-empty", "-m", "fixture"}));
        foreign = QFileInfo(foreign).canonicalFilePath();
        // The conversation's checkout is deleted before the daemon ever recorded its repository.
        QVERIFY(QDir(f.a).removeRecursively());
        const QString previous = QDir::currentPath();
        const auto restore = qScopeGuard([&previous] { QDir::setCurrent(previous); });
        QVERIFY(QDir::setCurrent(foreign));
        const auto page = f.call("session.worktrees", "gone", {{"repository_path", foreign}});
        QVERIFY(page.value("ok").toBool());
        QCOMPARE(page.value("repository_path").toString(), foreign);
        QVERIFY(!f.journal->worktreeRepositories().values().contains(foreign));
        QVERIFY(!page.value("repositories").toArray().contains(foreign));
    }
    void switchIsDurableIdempotentAndDoesNotMoveFiles() {
        Fixture f;
        QVERIFY(f.initialize());
        QFile dirty(f.a + "/untracked.txt");
        QVERIFY(dirty.open(QIODevice::WriteOnly));
        dirty.write("keep on A");
        dirty.close();
        const auto first = f.move(f.b, 1, "operation");
        QVERIFY(first.value("ok").toBool());
        QCOMPARE(f.move(f.b, 1, "operation"), first);
        QCOMPARE(f.journal->eventsAfter("conversation", 1, 0, 20).size(), 1);
        f.host.reset();
        f.journal.reset();
        f.journal = std::make_unique<LocalJournal>(f.directory.filePath("journal.sqlite"));
        f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get());
        QCOMPARE(f.move(f.b, 1, "operation"), first);
        QVERIFY(f.move(f.a, 2, "back").value("ok").toBool());
        const auto stored = f.journal->sessions().first();
        QCOMPARE(stored.id, "conversation");
        QCOMPARE(stored.generation, 1);
        QCOMPARE(stored.contextRevision, 3);
        QCOMPARE(stored.worktreePath, f.a);
        QCOMPARE(f.journal->conversationPath(stored), f.a);
        const auto history = f.journal->sessionContexts("conversation", 1);
        QCOMPARE(history.size(), 3);
        QCOMPARE(history[0].toObject().value("worktree_path").toString(), f.a);
        QCOMPARE(history[1].toObject().value("worktree_path").toString(), f.b);
        QCOMPARE(history[2].toObject().value("worktree_path").toString(), f.a);
        QVERIFY(QFileInfo::exists(f.a + "/untracked.txt"));
        QVERIFY(!QFileInfo::exists(f.b + "/untracked.txt"));
    }

    void sameProviderThreadReceivesNewCwdAndLegacySendIsFenced_data() {
        QTest::addColumn<bool>("anotherRepository");
        QTest::newRow("linked-worktree") << false;
        QTest::newRow("another-repository") << true;
    }
    void sameProviderThreadReceivesNewCwdAndLegacySendIsFenced() {
        QFETCH(bool, anotherRepository);
        Fixture f;
        QVERIFY(f.initialize());
        if (anotherRepository) {
            f.b = f.directory.filePath("another-repository");
            QVERIFY(QDir().mkpath(f.b));
            QVERIFY(git(f.b, {"init", "-b", "main"}));
            f.b = QFileInfo(f.b).canonicalFilePath();
        }
        QVERIFY(f.call("session.start_turn", "turn-a", {{"prompt", "hello"}}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().state, "ready", 5000);
        const auto thread = f.journal->sessions().first().threadId;
        QVERIFY(!thread.isEmpty());
        QVERIFY(f.move(f.b, 1, "switch-b").value("ok").toBool());
        QCOMPARE(f.call("session.start_turn", "legacy", {{"prompt", "old client"}})
                     .value("error_code")
                     .toString(),
                 "stale_context");
        QVERIFY(f.call("session.start_turn", "turn-b",
                       {{"prompt", "hello"}, {"expected_context_revision", 2}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().state, "ready", 5000);
        QCOMPARE(f.journal->sessions().first().threadId, thread);
        QVERIFY(f.move(f.a, 2, "switch-a").value("ok").toBool());
        QVERIFY(f.call("session.start_turn", "turn-a2",
                       {{"prompt", "hello"}, {"expected_context_revision", 3}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().state, "ready", 5000);
        QCOMPARE(f.journal->sessions().first().threadId, thread);
        const auto encodedPath = [](const QString& path) {
            auto json = QJsonDocument(QJsonArray{path}).toJson(QJsonDocument::Compact);
            return json.mid(1, json.size() - 2);
        };
        QCOMPARE(f.output().count("cwd:" + encodedPath(f.a)), 2);
        QCOMPARE(f.output().count("cwd:" + encodedPath(f.b)), 1);
        QList<qint64> contexts;
        for (const auto& entry : f.journal->eventsAfter("conversation", 1, 0, 100)) {
            const auto event = entry.toObject();
            if (event.value("event_type") == "user.message")
                contexts.append(
                    event.value("payload").toObject().value("context_revision").toInteger());
        }
        QCOMPARE(contexts, (QList<qint64>{1, 2, 3}));
        // Each move names the branch and the folder it went to, never the folder's path.
        QStringList folders;
        for (const auto& entry : f.journal->eventsAfter("conversation", 1, 0, 100)) {
            const auto event = entry.toObject();
            if (event.value("event_type") != "conversation.context_changed")
                continue;
            const auto payload = event.value("payload").toObject();
            QVERIFY(!payload.value("branch").toString().isEmpty());
            QVERIFY(!payload.value("branch").toString().startsWith("refs/"));
            folders.append(payload.value("worktree_name").toString());
            const auto encoded = QJsonDocument(payload).toJson(QJsonDocument::Compact);
            QVERIFY(!encoded.contains(encodedPath(f.a)) && !encoded.contains(encodedPath(f.b)));
        }
        QCOMPARE(folders, (QStringList{QFileInfo(f.b).fileName(), QFileInfo(f.a).fileName()}));
    }

    void newProviderEventsKeepTheirOriginAcrossSwitchAndRestart() {
        Fixture f;
        QVERIFY(f.initialize());
        QFile file(QDir(f.a).filePath("origin.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("A");
        file.close();
        QVERIFY(f.call("session.start_turn", "first", {{"prompt", "hello"}}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().state, "ready", 5000);
        const auto thread = f.journal->sessions().first().threadId;
        QCOMPARE(f.journal->turnContextRevision("conversation", 1, "turn-1"), 1);
        QVERIFY(f.move(f.b, 1, "move").value("ok").toBool());
        f.host.reset();
        f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get());
        auto emitItem = [&](const QString& turn, const QString& path) {
            const QJsonObject item{{"id", "late-file"},
                                   {"type", "fileChange"},
                                   {"changes", QJsonArray{QJsonObject{{"path", path}}}}};
            f.provider->notificationReceived(
                "item/completed", {{"threadId", thread}, {"turnId", turn}, {"item", item}});
            return f.journal->eventsAfter("conversation", 1, 0, 100)
                .last()
                .toObject()
                .value("payload")
                .toObject();
        };
        const auto explicitPath = emitItem("turn-1", file.fileName());
        QCOMPARE(explicitPath.value("context_revision").toInteger(), 1);
        QCOMPARE(explicitPath.value("resource_provenance").toString(), "explicit_path");
        QCOMPARE(explicitPath.value("resource_refs")
                     .toArray()
                     .first()
                     .toObject()
                     .value("path")
                     .toString(),
                 "origin.txt");
        QCOMPARE(emitItem("turn-1", "origin.txt").value("resource_provenance").toString(),
                 "unknown");
        const auto unknown = emitItem("legacy-turn", file.fileName());
        QCOMPARE(unknown.value("provenance").toString(), "unknown");
        QVERIFY(!unknown.contains("context_revision"));
    }

    void deletedWorktreeKeepsWorkingAndFollowsItsReplacement() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.move(f.b, 1, "select-feature").value("ok").toBool());
        QVERIFY(f.call("session.worktrees", "remember").value("ok").toBool());
        QVERIFY(git(f.a, {"worktree", "remove", f.b}));
        const auto page = f.call("session.worktrees", "after-delete");
        QVERIFY(page.value("ok").toBool());
        QVERIFY(page.value("switch_available").toBool());
        QCOMPARE(page.value("worktrees").toArray().size(), 1);
        // The turn runs in the primary worktree; the worktree it adds becomes the context.
        QVERIFY(f.call("session.start_turn", "fallback",
                       {{"prompt", "slow-start"},
                        {"worktree_path", f.b},
                        {"expected_context_revision", 2}})
                    .value("ok")
                    .toBool());
        QCOMPARE(f.journal->sessions().first().worktreePath, f.b);
        QTRY_VERIFY_WITH_TIMEOUT(f.output().contains("cwd:\"" + f.a.toUtf8() + "\""), 5000);
        const auto replacement = f.directory.filePath("feature-again");
        QVERIFY(git(f.a, {"worktree", "add", "-b", "feature-again", replacement}));
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().contextRevision, 3, 5000);
        QCOMPARE(f.journal->sessions().first().worktreePath,
                 QFileInfo(replacement).canonicalFilePath());
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().state, QString("ready"), 5000);
        QVERIFY(f.call("session.start_turn", "continued",
                       {{"prompt", "hello"}, {"expected_context_revision", 3}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().state, QString("ready"), 5000);
    }

    void transcriptLinksUseTheActualTurnCheckoutAcrossRecovery() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.move(f.b, 1, "select-original").value("ok").toBool());
        QVERIFY(f.call("session.worktrees", "remember-primary").value("ok").toBool());
        const auto writeNote = [](const QString& path, const QByteArray& contents) {
            QFile note(QDir(path).filePath("README.md"));
            return note.open(QIODevice::WriteOnly) && note.write(contents) == contents.size();
        };
        QVERIFY(writeNote(f.a, "primary"));
        QVERIFY(writeNote(f.b, "original"));
        const auto start = [&](const QString& id) {
            return f
                .call("session.start_turn", id,
                      {{"prompt", "hello"}, {"expected_context_revision", 2}})["ok"]
                .toBool();
        };
        const auto stored = [&](const QString& id) {
            for (const auto& session : f.journal->sessions())
                if (session.id == id)
                    return session;
            return StoredSession{};
        };
        const auto recordLink = [&](const QString& turn,
                                    const QString& sessionId = "conversation") {
            const auto session = stored(sessionId);
            f.provider->notificationReceived(
                "item/completed", {{"threadId", session.threadId},
                                   {"turnId", turn},
                                   {"item", QJsonObject{{"id", "note-" + turn},
                                                        {"type", "agentMessage"},
                                                        {"text", "[Note](README.md)"}}}});
            return f.journal->compactedEventsAfter(sessionId, 1, session.lastCursor, 1)
                .events.at(0)
                .toObject()
                .value("cursor")
                .toInteger();
        };
        const auto resolve = [&](qint64 cursor, const QString& label,
                                 const QString& sessionId = "conversation") {
            auto command = request("session.resource.resolve", label,
                                   {{"event_cursor", cursor}, {"path", "README.md"}});
            command.insert("session_id", sessionId);
            return f.host->handleCommand(command, "isolated-context-test");
        };
        QVERIFY(start("start-original"));
        QTRY_COMPARE(f.journal->sessions().first().state, QString("ready"));
        const auto original = recordLink("turn-1");
        QVERIFY(original > 0);
        QCOMPARE(resolve(original, "original-live")["worktree_path"].toString(), f.b);

        // Preserve the same directory identity while the conversation runs from the primary.
        const auto parked = f.directory.filePath("parked");
        QVERIFY(git(f.a, {"worktree", "move", f.b, parked}));
        QVERIFY(start("start-fallback"));
        QTRY_COMPARE(f.journal->sessions().first().state, QString("ready"));
        QVERIFY(f.output().contains("cwd:\"" + f.a.toUtf8() + "\""));
        const auto fallback = recordLink("turn-2");
        QVERIFY(fallback > original);
        QCOMPARE(resolve(fallback, "fallback-live")["worktree_path"].toString(), f.a);
        QVERIFY(git(f.a, {"worktree", "move", parked, f.b}));
        QCOMPARE(resolve(fallback, "fallback-after-restore")["worktree_path"].toString(), f.a);
        QCOMPARE(resolve(original, "original-after-restore")["worktree_path"].toString(), f.b);

        const auto noReceipt = f.journal->appendEvent(
            "conversation", 1, "item.completed",
            {{"resource_refs",
              QJsonArray{QJsonObject{{"context_revision", 2}, {"path", "README.md"}}}}});
        QVERIFY(noReceipt > fallback);
        QJsonObject forkReply;
        f.host->forkSession(request("session.fork", "fork-links", {{"fork_session_id", "fork"}}),
                            [&](const QJsonObject& reply) { forkReply = reply; });
        QTRY_VERIFY(!forkReply.isEmpty());
        QVERIFY2(forkReply["ok"].toBool(), qPrintable(QString(QJsonDocument(forkReply).toJson())));
        const auto forkResolve = [&](qint64 cursor, const QString& label) {
            return resolve(cursor, label, "fork");
        };
        const auto restart = [&] {
            f.host.reset();
            f.journal.reset();
            f.journal = std::make_unique<LocalJournal>(f.directory.filePath("journal.sqlite"));
            f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get());
        };
        restart();
        QVERIFY(f.journal->isOpen());
        QCOMPARE(forkResolve(original, "fork-original")["worktree_path"].toString(), f.b);
        QCOMPARE(forkResolve(fallback, "fork-fallback")["worktree_path"].toString(), f.a);
        QCOMPARE(forkResolve(noReceipt, "fork-no-receipt")["error_code"].toString(),
                 "resource_context_unknown");

        // A newly created linked worktree at the same path runs at the same revision,
        // but must never inherit the old turn's identity.
        QVERIFY(git(f.a, {"worktree", "move", f.b, parked}));
        QVERIFY(git(f.a, {"worktree", "add", "-b", "recreated", f.b}));
        QVERIFY(writeNote(f.b, "recreated"));
        QVERIFY(start("start-recreated"));
        QTRY_COMPARE(stored("conversation").state, QString("ready"));
        QCOMPARE(stored("conversation").contextRevision, 2);
        const auto recreated = recordLink("turn-3");
        QVERIFY(recreated > fallback);
        auto newForkTurn = request("session.start_turn", "start-fork-turn",
                                   {{"prompt", "hello"}, {"expected_context_revision", 2}});
        newForkTurn.insert("session_id", "fork");
        QVERIFY(f.host->handleCommand(newForkTurn, "isolated-context-test")["ok"].toBool());
        QTRY_COMPARE(stored("fork").state, QString("ready"));
        const auto forkCursor = recordLink("turn-4", "fork");
        QVERIFY(forkCursor > noReceipt);
        restart();
        QVERIFY(f.journal->isOpen());
        QCOMPARE(resolve(original, "original-replayed")["error_code"].toString(),
                 "resource_context_unknown");
        QCOMPARE(resolve(fallback, "fallback-replayed")["worktree_path"].toString(), f.a);
        QCOMPARE(resolve(recreated, "recreated-replayed")["worktree_path"].toString(), f.b);
        QCOMPARE(forkResolve(original, "fork-replaced")["error_code"].toString(),
                 "resource_context_unknown");
        QCOMPARE(forkResolve(fallback, "fork-fallback-restarted")["worktree_path"].toString(), f.a);
        QCOMPARE(forkResolve(forkCursor, "fork-own-turn")["worktree_path"].toString(), f.b);
    }

    void movedWorktreeLeftBehindALinkKeepsItsConversation() {
        Fixture f;
        QVERIFY(f.initialize());
        const auto before = f.directory.filePath("before-move");
        QVERIFY(QDir().mkpath(before));
        const auto recorded = QFileInfo(before).canonicalFilePath();
        auto start = request("session.start_turn", "before-move",
                             {{"prompt", "hello"}, {"worktree_path", recorded}});
        start.insert("session_id", "moved-conversation");
        QVERIFY(f.host->handleCommand(start, "isolated-context-test").value("ok").toBool());
        const auto stored = [&f] {
            for (const auto& session : f.journal->sessions())
                if (session.id == QStringLiteral("moved-conversation"))
                    return session;
            return StoredSession{};
        };
        QTRY_COMPARE_WITH_TIMEOUT(stored().state, QString("ready"), 5000);
        QCOMPARE(stored().worktreePath, recorded);

        // The checkout moves to another volume and a link takes its old place.
        const auto after = f.directory.filePath("after-move");
        QVERIFY(QDir().rename(before, after));
        const auto linked = faifocode::test::createSymlink(after, before, true);
        QVERIFY2(linked.isEmpty(), qPrintable(linked));
        const auto resolved = QFileInfo(after).canonicalFilePath();
        QVERIFY(resolved != recorded);
        for (const auto& path : {resolved, recorded}) {
            auto next = request("session.start_turn", "after-move-" + path,
                                {{"prompt", "hello"}, {"worktree_path", path}});
            next.insert("session_id", "moved-conversation");
            const auto reply = f.host->handleCommand(next, "isolated-context-test");
            QVERIFY2(reply.value("ok").toBool(),
                     qPrintable(QString::fromUtf8(QJsonDocument(reply).toJson())));
            QTRY_COMPARE_WITH_TIMEOUT(stored().state, QString("ready"), 5000);
            // The provider history was recorded under the old path; the session keeps it.
            QCOMPARE(stored().worktreePath, recorded);
        }
    }

    void runningTurnCanChooseNextWorktree_data() {
        QTest::addColumn<bool>("anotherRepository");
        QTest::newRow("linked-worktree") << false;
        QTest::newRow("another-repository") << true;
    }
    void runningTurnCanChooseNextWorktree() {
        QFETCH(bool, anotherRepository);
        Fixture f;
        QVERIFY(f.initialize());
        if (anotherRepository) {
            f.b = f.directory.filePath("running-target");
            QVERIFY(QDir().mkpath(f.b));
            QVERIFY(git(f.b, {"init", "-b", "next"}));
            f.b = QFileInfo(f.b).canonicalFilePath();
        }
        QVERIFY(f.call("session.start_turn", "start", {{"prompt", "hang"}}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().state, QString("running"), 5000);
        QVERIFY(f.call("session.worktrees", "running-list").value("switch_available").toBool());
        QVERIFY(f.move(f.b, 1, "next-context").value("ok").toBool());
        QCOMPARE(f.journal->sessions().first().state, QString("running"));
        QCOMPARE(f.journal->sessions().first().worktreePath, f.b);
        const auto turnId = f.journal->sessions().first().turnId;
        QVERIFY(!turnId.isEmpty());
        QCOMPARE(f.journal->turnContextRevision("conversation", 1, turnId), 1);
        const auto stored = f.journal->sessions().first();
        const auto receipt = f.host->handleAgentCommand(
            f.host->agentToken(stored.id), "agents.request_user_decision",
            {{"summary", "Proceed in the original checkout?"},
             {"choices",
              QJsonArray{
                  QJsonObject{{"id", "yes"}, {"label", "Proceed"}, {"reply", "Proceed in A."}},
                  QJsonObject{{"id", "no"}, {"label", "Decline"}, {"reply", "Do not proceed."}}}}});
        QVERIFY(receipt.value("ok").toBool());
        f.provider->notificationReceived(
            "turn/completed", {{"threadId", stored.threadId},
                               {"turn", QJsonObject{{"id", turnId}, {"status", "completed"}}}});
        const auto decision =
            f.journal->decisionTurnEvent(stored.id, 1, stored.currentTurnSequence, "turn.completed")
                .value("payload")
                .toObject()
                .value("decision_request")
                .toObject();
        QCOMPARE(decision.value("request_id"), receipt.value("request_id"));
        QCOMPARE(decision.value("context_revision").toInteger(), 1);
        QVERIFY(
            !f.call("session.transcript_window", "window").contains("active_decision_request_id"));
        for (int revision : {1, 2}) {
            const auto answer = agent_test::localOwnerRequest(
                f.host.get(), request("session.decision.answer", QUuid::createUuid().toString(),
                                      {{"request_id", receipt.value("request_id")},
                                       {"revision", receipt.value("revision")},
                                       {"turn_sequence", stored.currentTurnSequence},
                                       {"expected_context_revision", revision},
                                       {"choice_id", "yes"}}));
            QCOMPARE(answer.value("error_code").toString(), "stale_decision");
        }
        QCOMPARE(f.journal->sessions().first().currentTurnSequence, stored.currentTurnSequence);
    }

    void startingAndPendingApprovalCannotSwitch() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(
            f.call("session.start_turn", "start", {{"prompt", "approve"}}).value("ok").toBool());
        QCOMPARE(f.move(f.b, 1, "starting").value("error_code").toString(), "session_busy");
        QTRY_VERIFY_WITH_TIMEOUT(!f.call("session.pending_approvals", "pending")
                                      .value("pending_approvals")
                                      .toArray()
                                      .isEmpty(),
                                 5000);
        QCOMPARE(f.move(f.b, 1, "waiting").value("error_code").toString(), "session_busy");
        QCOMPARE(f.journal->sessions().first().worktreePath, f.a);
    }

    void contextCommitRollsBackWhenDurableResultCannotBeStored() {
        Fixture f;
        QVERIFY(f.initialize());
        const auto name = QStringLiteral("context-failure-test");
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", name);
            database.setDatabaseName(f.journal->databasePath());
            QVERIFY(database.open());
            QSqlQuery query(database);
            QVERIFY(query.exec(
                "CREATE TRIGGER fail_result BEFORE INSERT ON command_results "
                "WHEN NEW.message_id = 'fail' BEGIN SELECT RAISE(ABORT, 'fixture'); END"));
        }
        QSqlDatabase::removeDatabase(name);
        QCOMPARE(f.move(f.b, 1, "fail").value("error_code").toString(), "journal_error");
        QCOMPARE(f.journal->sessions().first().contextRevision, 1);
        QCOMPARE(f.journal->sessions().first().worktreePath, f.a);
        QCOMPARE(f.journal->sessionContexts("conversation", 1).size(), 1);
        QVERIFY(f.journal->eventsAfter("conversation", 1, 0, 20).isEmpty());
        QVERIFY(f.journal->commandResult("fail").value("ok") != true);
    }

    void legacyJournalDoesNotBackfillAndStaleWriterCannotUndoSwitch() {
        Fixture f;
        QVERIFY(f.initialize());
        f.host.reset();
        f.journal.reset();
        const auto name = QStringLiteral("context-migration-test");
        {
            auto database = QSqlDatabase::addDatabase("QSQLITE", name);
            database.setDatabaseName(f.directory.filePath("journal.sqlite"));
            QVERIFY(database.open());
            QSqlQuery query(database);
            QVERIFY(query.exec("DROP TABLE session_contexts"));
            QVERIFY(query.exec("ALTER TABLE sessions DROP COLUMN context_revision"));
        }
        QSqlDatabase::removeDatabase(name);
        f.journal = std::make_unique<LocalJournal>(f.directory.filePath("journal.sqlite"));
        QVERIFY(f.journal->isOpen());
        const auto original = f.journal->sessions().first();
        QCOMPARE(original.contextRevision, 1);
        QVERIFY(f.journal->sessionContexts("conversation", 1).isEmpty());
        f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get());
        QVERIFY(f.move(f.b, 1, "switch").value("ok").toBool());
        QVERIFY(!f.journal->upsertSession(original));
        QCOMPARE(f.journal->sessions().first().contextRevision, 2);
        QCOMPARE(f.journal->sessions().first().worktreePath, f.b);
    }

    void selectingCurrentWorktreeDoesNotCreateANewContext() {
        Fixture f;
        QVERIFY(f.initialize());
        const auto result = f.move(f.a, 1, "same");
        QVERIFY(result.value("ok").toBool());
        QCOMPARE(result.value("context_revision").toInteger(), 1);
        QCOMPARE(f.journal->sessionContexts("conversation", 1).size(), 1);
        QVERIFY(f.journal->eventsAfter("conversation", 1, 0, 20).isEmpty());
    }

    void staleSteerIsFencedButApprovalStillWorksAfterSwitch() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.move(f.b, 1, "switch").value("ok").toBool());
        QCOMPARE(f.call("session.steer", "old-steer", {{"prompt", "old scope"}})
                     .value("error_code")
                     .toString(),
                 "stale_context");
        QCOMPARE(f.call("session.steer", "valid-steer",
                        {{"prompt", "new scope"}, {"expected_context_revision", 2}})
                     .value("error_code")
                     .toString(),
                 "turn_not_running");
        QVERIFY(f.call("session.start_turn", "start",
                       {{"prompt", "approve"}, {"expected_context_revision", 2}})
                    .value("ok")
                    .toBool());
        QJsonArray pending;
        QTRY_VERIFY_WITH_TIMEOUT(!(pending = f.call("session.pending_approvals", "pending")
                                                 .value("pending_approvals")
                                                 .toArray())
                                      .isEmpty(),
                                 5000);
        const auto approval = pending.first().toObject().value("approval_id");
        const auto result =
            f.host->handleCommand(request("approval.resolve", "resolve",
                                          {{"approval_id", approval},
                                           {"resolution", QJsonObject{{"decision", "accept"}}}}),
                                  "cloud-control-v2");
        QVERIFY(result.value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(f.journal->sessions().first().state, "ready", 5000);
        QCOMPARE(f.journal->sessions().first().contextRevision, 2);
    }

    void providerCatalogIsSharedAndAccountChangesInvalidateIt() {
        Fixture f;
        QVERIFY(f.initialize());
        QFile executable(scriptSourcePath(f.directory.filePath(fixtureName("fake-codex"))));
        QVERIFY(executable.open(QIODevice::ReadOnly));
        auto script = executable.readAll();
        executable.close();
        script.replace("elif method == 'model/list':\n",
                       "elif method == 'model/list':\n        log('model-list')\n");
        QVERIFY(executable.open(QIODevice::WriteOnly | QIODevice::Truncate));
        executable.write(script);
        executable.close();
        int replies = 0;
        const auto accept = [&](const QJsonObject& result, const QString& error) {
            QVERIFY2(error.isEmpty(), qPrintable(error));
            QVERIFY(!result.value("catalog").toArray().isEmpty());
            ++replies;
        };
        f.host->handleProviderQuery(
            {{"message_type", "provider.configuration_catalog"}, {"session_id", "conversation"}},
            accept);
        QTRY_COMPARE(replies, 1);
        QCOMPARE(f.output().count("model-list"), 1);
        f.host->handleProviderQuery({{"message_type", "provider.configuration_catalog"}}, accept);
        QCOMPARE(replies, 2); // Synchronous cache response even from another scope.
        QCOMPARE(f.output().count("model-list"), 1);
        f.provider->notificationReceived("account/updated", {});
        f.host->handleProviderQuery({{"message_type", "provider.configuration_catalog"}}, accept);
        QTRY_COMPARE(replies, 3);
        QCOMPARE(f.output().count("model-list"), 2);
    }

    void desktopAndPhoneShareConfigurationWithoutResettingPermission() {
        Fixture f;
        QVERIFY(f.initialize());
        const auto desktop = f.call("session.configuration.apply", "desktop",
                                    {{"desktop_selection", true},
                                     {"expected_revision", 1},
                                     {"model", "fixture-model"},
                                     {"effort", "low"},
                                     {"execution_policy", "full"},
                                     {"risk_acknowledged", true}});
        QVERIFY(desktop.value("ok").toBool());
        QCOMPARE(desktop.value("revision").toInteger(), 2);
        QVERIFY(f.move(f.b, 1, "switch-settings").value("ok").toBool());
        const auto read = f.host->handleCommand(
            request("session.configuration.read", "phone-read", {{"resource_context_revision", 2}}),
            "cloud-control-v2");
        QCOMPARE(read.value("effective").toObject().value("execution_policy").toString(), "full");
        QCOMPARE(read.value("effective").toObject().value("model").toString(), "fixture-model");
        const auto light = f.host->handleCommand(
            request("session.configuration.read", "phone-light",
                    {{"resource_context_revision", 2}, {"effective_only", true}}),
            "cloud-control-v2");
        QVERIFY(light.value("effective_only").toBool());
        QCOMPARE(light.value("effective"), read.value("effective"));
        QVERIFY(!light.contains("models"));
        QVERIFY(!light.contains("catalog_revision"));

        const auto model = f.call("session.configuration.apply", "desktop-model",
                                  {{"desktop_selection", true},
                                   {"expected_revision", 2},
                                   {"model", "another-model"},
                                   {"effort", "high"}});
        QVERIFY(model.value("ok").toBool());
        QCOMPARE(model.value("effective").toObject().value("execution_policy").toString(), "full");
        const auto mobile =
            f.host->handleCommand(request("session.execution_policy.apply", "phone-policy",
                                          {{"resource_context_revision", 2},
                                           {"expected_revision", 3},
                                           {"execution_policy", "ask"}}),
                                  "cloud-control-v2");
        QVERIFY(mobile.value("ok").toBool());
        const auto listed =
            f.call("session.list", "list-settings").value("sessions").toArray().first().toObject();
        QCOMPARE(listed.value("configuration_revision").toInteger(), 4);
        QCOMPARE(listed.value("effective").toObject().value("execution_policy").toString(), "ask");
        const auto stale =
            f.call("session.configuration.apply", "stale-desktop",
                   {{"desktop_selection", true}, {"expected_revision", 3}, {"model", "old"}});
        QCOMPARE(stale.value("error_code").toString(), "stale_configuration");
        const auto attack =
            f.host->handleCommand(request("session.configuration.apply", "remote-catalog-bypass",
                                          {{"desktop_selection", true},
                                           {"resource_context_revision", 2},
                                           {"expected_revision", 4},
                                           {"model", "unknown"}}),
                                  "cloud-control-v2");
        QCOMPARE(attack.value("error_code").toString(), "stale_model_catalog");
        f.host = std::make_unique<SessionHost>(f.journal.get(), f.provider.get());
        const auto restored = f.call("session.configuration.read", "after-restart");
        QCOMPARE(restored.value("revision").toInteger(), 4);
        QCOMPARE(restored.value("effective").toObject().value("model").toString(), "another-model");
    }

    void relaySettingsAndAttachmentsRequireCurrentContext() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.move(f.b, 1, "switch-settings").value("ok").toBool());
        const QStringList types{"session.configuration.read",     "session.configuration.apply",
                                "session.execution_policy.apply", "session.mode.apply",
                                "attachment.stage.begin",         "attachment.stage.chunk",
                                "attachment.stage.commit",        "attachment.stage.cancel"};
        for (const auto& type : types) {
            for (const auto revision : {0, 1, 2}) {
                QJsonObject payload;
                if (revision)
                    payload.insert("resource_context_revision", revision);
                const auto result = f.host->handleCommand(
                    request(type, type + QString::number(revision), payload), "cloud-control-v2");
                if (revision == 2) {
                    QVERIFY2(result.value("error_code") != "context_upgrade_required",
                             qPrintable(type));
                    if (type == "session.configuration.read")
                        QVERIFY(result.value("ok").toBool());
                } else
                    QCOMPARE(result.value("error_code").toString(), "context_upgrade_required");
            }
        }
    }

    void transcriptReadsAreNotFencedByTheCurrentWorktree() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.move(f.b, 1, "switch-reads")["ok"].toBool());
        for (const QString& kind :
             {QString("session.output.read"), QString("session.media.read")}) {
            const auto result = f.host->handleCommand(request(kind, kind,
                                                              {{"item_id", "missing"},
                                                               {"turn_sequence", 1},
                                                               {"media_ref", "sha256:missing"}}),
                                                      "cloud-control-v2");
            // A missing historical resource gets its own error, never a context/offline error.
            QVERIFY(!result["ok"].toBool());
            QVERIFY(result["error_code"] != "context_upgrade_required");
        }
        const auto pathRead = f.host->handleCommand(
            request("session.media.read", "path-read", {{"path", "picture.png"}}),
            "cloud-control-v2");
        QCOMPARE(pathRead["error_code"].toString(), QString("context_upgrade_required"));
    }

    void relayRequiresContextFenceAfterSwitch() {
        Fixture f;
        QVERIFY(f.initialize());
        QVERIFY(f.move(f.b, 1, "local-switch").value("ok").toBool());
        const auto command = request("session.start_turn", "remote-start", {{"prompt", "hello"}});
        const auto result = f.host->handleCommand(command, "cloud-control-v2");
        QCOMPARE(result.value("error_code").toString(), "context_upgrade_required");
        QVERIFY(f.journal->sessions().first().threadId.isEmpty());
        QCOMPARE(
            f.host
                ->handleCommand(request("session.pending_approvals", "pending"), "cloud-control-v2")
                .value("ok")
                .toBool(),
            true);
    }
};

QTEST_GUILESS_MAIN(DaemonWorktreeContextTest)
#include "DaemonWorktreeContextTest.moc"
