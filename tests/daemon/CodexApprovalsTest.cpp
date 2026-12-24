// What a person reads before Codex runs a command, changes files or calls a tool, and before
// another provider calls one: the exact copy for this machine and SSH, and the redacted one that
// the journal, the relay and phones get.
#include "runtime/CodexApprovals.h"
#include "ApprovalLeaves.h"
#include "FakeClaude.h"
#include "FakeCodex.h"
#include "protocol/DaemonProtocol.h"
#include "providers/ClaudeAdapter.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

namespace faifocode::daemon {
namespace {

const QString readLocally = QStringLiteral("Read all of it in FaifoCode");

QByteArray json(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}
QString command(const QJsonObject& question) { return question.value("command").toString(); }
QString reason(const QJsonObject& question) { return question.value("reason").toString(); }
bool complete(const QJsonObject& question) {
    return question.value("command_complete").toBool(false);
}

// Made up when the test runs, so that no scan takes it for a real one.
QString madeUpSecret() { return QStringLiteral("made-up-") + QString::number(918273645); }

QJsonObject change(const QString& type, const QString& path, const QString& diff,
                   const QString& movePath = {}) {
    QJsonObject kind{{"type", type}};
    if (type == "update")
        kind.insert("move_path", movePath.isEmpty() ? QJsonValue() : QJsonValue(movePath));
    return {{"path", path}, {"kind", kind}, {"diff", diff}};
}
QJsonObject patchUpdated(const QString& id, const QJsonArray& changes) {
    return {{"itemId", id}, {"changes", changes}};
}
QJsonObject started(const QString& id, const QJsonArray& changes) {
    return {{"item", QJsonObject{{"id", id}, {"type", "fileChange"}, {"changes", changes}}}};
}
const QString patchMethod = QStringLiteral("item/fileChange/patchUpdated");
const QString startMethod = QStringLiteral("item/started");

ApprovalQuestion fileQuestion(const QJsonArray& changes, const QJsonObject& more = {}) {
    CodexFileChanges known;
    known.note(startMethod, started("f1", changes));
    auto params = more;
    params.insert("itemId", "f1");
    return codexFileChangeQuestion(params, known);
}

QJsonObject toolRequest(QJsonObject meta) {
    meta.insert("codex_approval_kind", "mcp_tool_call");
    return {{"serverName", "docs"},
            {"mode", "form"},
            {"message", "Allow docs to run tool \"publish\"?"},
            {"_meta", meta},
            {"requestedSchema", QJsonObject{{"type", "object"}, {"properties", QJsonObject{}}}}};
}

// One conversation at the Ask permission with a fake provider.
struct Conversation final {
    QTemporaryDir directory;
    LocalJournal journal{directory.filePath("journal.sqlite")};
    CodexAdapter codex{directory.filePath(fixtureName("fake-codex"))};
    ClaudeAdapter claude{directory.filePath(fixtureName("fake-claude"))};
    std::unique_ptr<SessionHost> host;

    ~Conversation() {
        codex.stop();
        claude.stop();
    }
    bool open(const QString& provider) {
        if (!writeFakeCodex(directory.filePath(fixtureName("fake-codex")), log("codex")) ||
            !writeFakeClaude(directory.filePath(fixtureName("fake-claude")), log("claude")))
            return false;
        StoredSession session;
        session.id = "chat";
        session.generation = 1;
        session.worktreePath = directory.path();
        session.adapter = provider;
        session.state = "idle";
        session.executionPolicy = "ask";
        if (!journal.upsertSession(session))
            return false;
        host = std::make_unique<SessionHost>(&journal, &codex, &claude);
        return true;
    }
    QString log(const QString& provider) const { return directory.filePath(provider + ".log"); }
    bool write(const QString& path, const QByteArray& content) const {
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
    }
    // What Codex sends in the next turn, in order; a message with an id is a request.
    bool codexSends(const QList<QJsonObject>& messages) const {
        QByteArray lines;
        for (const auto& message : messages)
            lines += json(message) + '\n';
        return write(log("codex") + ".requests", lines);
    }
    QJsonObject call(const QString& type, const QJsonObject& payload, const QString& client) const {
        return host->handleCommand({{"protocol_version", protocol::currentVersion},
                                    {"message_id", QUuid::createUuid().toString()},
                                    {"message_type", type},
                                    {"sent_at", protocol::timestamp()},
                                    {"session_id", "chat"},
                                    {"session_generation", 1},
                                    {"payload", payload}},
                                   client);
    }
    // Empty when the turn starts, otherwise why it did not.
    QByteArray startTurn(const QString& provider, const QString& prompt) const {
        const auto reply = call("session.start_turn",
                                {{"prompt", prompt},
                                 {"client_message_id", QUuid::createUuid().toString()},
                                 {"options", QJsonObject{{"provider", provider}}}},
                                "desktop-test");
        return reply.value("ok").toBool() ? QByteArray() : json(reply);
    }
    QJsonArray pending(const QString& client = "desktop-test") const {
        return call("session.pending_approvals", {}, client).value("pending_approvals").toArray();
    }
    QJsonObject onlyQuestion(const QString& client = "desktop-test") const {
        const auto questions = pending(client);
        return questions.size() == 1 ? questions.first().toObject() : QJsonObject{};
    }
    // The approval as the journal has it, which is what goes out to phones.
    QJsonObject recorded() const {
        QJsonObject found;
        for (const auto& event : journal.eventsAfter("chat", 1, 0))
            if (event.toObject().value("event_type") == "approval.requested")
                found = event.toObject().value("payload").toObject();
        return found;
    }
    bool answer(const QString& decision) const {
        return call("approval.resolve",
                    {{"approval_id", onlyQuestion().value("approval_id")},
                     {"resolution", QJsonObject{{"decision", decision}}}},
                    "desktop-test")
            .value("ok")
            .toBool();
    }
    QByteArray providerLog(const QString& provider) const {
        QFile file(log(provider));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    bool turnEnded() const {
        for (const auto& event : journal.eventsAfter("chat", 1, 0))
            if (event.toObject().value("event_type") == "turn.completed")
                return true;
        return false;
    }
};

} // namespace

class CodexApprovalsTest final : public QObject {
    Q_OBJECT

  private slots:
    // Commands.
    void aPlainCommandAddsNothing() {
        const auto question = codexCommandQuestion({{"itemId", "c1"},
                                                    {"command", "ls -la"},
                                                    {"cwd", "/w/app"},
                                                    {"reason", "Look around"},
                                                    {"additionalPermissions", QJsonValue()},
                                                    {"networkApprovalContext", QJsonValue()}});
        QCOMPARE(command(question.local), "ls -la");
        QCOMPARE(question.local.value("cwd").toString(), "/w/app");
        QCOMPARE(reason(question.local), "Look around");
        QVERIFY(complete(question.local));
        QCOMPARE(command(question.outgoing), "ls -la");
        QCOMPARE(reason(question.outgoing), "Look around");
        QVERIFY(complete(question.outgoing));
        QVERIFY(!question.outgoing.contains("cwd"));
        QCOMPARE(question.outgoing.value("item_id").toString(), "c1");
        QCOMPARE(question.outgoing.value("request_type").toString(), "command");
    }

    void secretsInACommandAndItsReasonStayHere() {
        const auto secret = madeUpSecret();
        const auto question = codexCommandQuestion(
            {{"command", "deploy --token " + secret}, {"reason", "Runs with token=" + secret}});
        QVERIFY(command(question.local).contains(secret));
        QVERIFY(reason(question.local).contains(secret));
        QVERIFY(complete(question.local));
        QVERIFY(!json(question.outgoing).contains(secret.toUtf8()));
        QVERIFY(!complete(question.outgoing));
        QVERIFY(reason(question.outgoing).contains("may be secret are hidden here"));
        QVERIFY(reason(question.outgoing).contains(readLocally));
    }

    void aCommandWithoutTextSaysSo_data() {
        QTest::addColumn<QJsonObject>("params");
        QTest::newRow("missing") << QJsonObject{};
        QTest::newRow("null") << QJsonObject{{"command", QJsonValue()}};
        QTest::newRow("empty") << QJsonObject{{"command", ""}};
    }
    void aCommandWithoutTextSaysSo() {
        QFETCH(QJsonObject, params);
        const auto question = codexCommandQuestion(params);
        for (const auto& copy : {question.local, question.outgoing}) {
            QVERIFY(reason(copy).contains("did not say which command"));
            QVERIFY(!complete(copy));
            // Nobody else knows more.
            QVERIFY(!reason(copy).contains(readLocally));
        }
    }

    void anOlderArgumentListIsShown() {
        const auto question = codexCommandQuestion({{"command", QJsonArray{"echo", "a b"}}});
        QCOMPARE(command(question.local), R"(["echo","a b"])");
        QVERIFY(complete(question.local));
        QCOMPARE(command(question.outgoing), command(question.local));
        QVERIFY(complete(question.outgoing));
    }

    // The same arguments are hidden whether a tool gets them or an older command has them.
    void anArgumentListIsRedactedLikeToolInput() {
        const auto secret = madeUpSecret();
        const QJsonArray arguments{"deploy",
                                   "--token",
                                   secret + "-1",
                                   "--password=" + secret + "-2",
                                   "Authorization: Bearer " + secret + "-3",
                                   QJsonObject{{"api_key", secret + "-4"}},
                                   "loud"};
        const auto asCommand = codexCommandQuestion({{"command", arguments}});
        const auto asInput = codexToolQuestion(toolRequest({{"tool_params", arguments}}));
        for (int index = 1; index <= 4; ++index)
            QVERIFY(command(asCommand.local).contains(secret + QString("-%1").arg(index)));
        QVERIFY(complete(asCommand.local));
        for (const auto& question : {asCommand, asInput}) {
            QVERIFY2(!json(question.outgoing).contains(secret.toUtf8()),
                     json(question.outgoing).constData());
            QVERIFY(command(question.outgoing).contains("loud"));
            QVERIFY(!complete(question.outgoing));
            QVERIFY(reason(question.outgoing).contains("may be secret are hidden here"));
        }
        const auto parsed = [](const QJsonObject& question) {
            return QJsonDocument::fromJson(command(question).toUtf8()).array();
        };
        QCOMPARE(parsed(asCommand.outgoing).size(), arguments.size());
        QCOMPARE(parsed(asCommand.outgoing), parsed(asInput.outgoing));
    }

    void aNetworkRequestNamesItsHost() {
        const auto question =
            codexCommandQuestion({{"command", QJsonValue()},
                                  {"networkApprovalContext",
                                   QJsonObject{{"host", QString("example.com") + QChar(0x202E)},
                                               {"protocol", "https"}}}});
        for (const auto& copy : {question.local, question.outgoing}) {
            QVERIFY2(reason(copy).contains("connect to example.com\\u{202E} (https)"),
                     qPrintable(reason(copy)));
            QVERIFY(reason(copy).contains("did not say which command needs this"));
            QVERIFY(!complete(copy));
        }
    }

    void extraPermissionsAreListed() {
        const auto secret = madeUpSecret();
        const auto entry = [](const QJsonObject& path, const QString& access) {
            return QJsonObject{{"path", path}, {"access", access}};
        };
        const QJsonObject files{
            {"read", QJsonArray{"/repeated"}},
            {"entries",
             QJsonArray{
                 entry({{"type", "path"}, {"path", "/w/notes\nforged"}}, "read"),
                 entry({{"type", "path"}, {"path", "/w/token=" + secret}}, "write"),
                 entry({{"type", "glob_pattern"}, {"pattern", "/w/**/*.env"}}, "deny"),
                 entry({{"type", "special"}, {"value", QJsonObject{{"kind", "root"}}}}, "write"),
                 entry({{"type", "special"}, {"value", QJsonObject{{"kind", "moon"}}}}, "read"),
                 entry({{"type", "path"}, {"path", "/x"}}, "own")}},
            {"globScanMaxDepth", 3}};
        const auto question = codexCommandQuestion(
            {{"command", "make"},
             {"additionalPermissions", QJsonObject{{"network", QJsonObject{{"enabled", true}}},
                                                   {"fileSystem", files},
                                                   {"camera", true}}}});
        const auto text = reason(question.local);
        for (const auto* line : {"- use the network", "- read /w/notes\\u{A}forged",
                                 "- no access to everything that matches /w/**/*.env",
                                 "- change every file on the computer", R"(- "own" /x)",
                                 "- globScanMaxDepth: 3", "- camera: true", R"("kind":"moon")"})
            QVERIFY2(text.contains(line), qPrintable(QString(line) + " not in " + text));
        QVERIFY(text.contains(secret));
        QVERIFY(!text.contains("/repeated"));
        QVERIFY(complete(question.local));
        QVERIFY(!json(question.outgoing).contains(secret.toUtf8()));
        QVERIFY(reason(question.outgoing).contains("- change every file on the computer"));
        QVERIFY(reason(question.outgoing).contains(readLocally));
        QVERIFY(!complete(question.outgoing));

        const auto older = codexCommandQuestion(
            {{"command", "make"},
             {"additionalPermissions",
              QJsonObject{{"fileSystem", QJsonObject{{"read", QJsonArray{"/a"}},
                                                     {"write", QJsonArray{"/b"}}}}}}});
        QVERIFY(reason(older.local).contains("- read /a\n- change /b"));
    }

    // What this version does not know is shown as JSON, where a value no longer follows its name.
    void unknownPermissionsAreRedactedByName() {
        const auto secret = madeUpSecret();
        const QJsonObject entry{
            {"path", QJsonObject{{"type", "vault"}, {"password", secret + "-1"}}},
            {"access", QJsonObject{{"token", secret + "-2"}}}};
        const auto question = codexCommandQuestion(
            {{"command", "make"},
             {"networkApprovalContext",
              QJsonObject{{"host", "example.com"}, {"protocol", "token=" + secret + "-3"}}},
             {"additionalPermissions",
              QJsonObject{{"fileSystem", QJsonObject{{"entries", QJsonArray{entry}}}},
                          {"access_token", secret + "-4"},
                          {"vault", QJsonObject{{"passphrase", secret + "-5"}}}}}});
        for (int index = 1; index <= 5; ++index)
            QVERIFY(reason(question.local).contains(secret + QString("-%1").arg(index)));
        QVERIFY2(!json(question.outgoing).contains(secret.toUtf8()),
                 json(question.outgoing).constData());
        QVERIFY(reason(question.outgoing).contains("- access_token: "));
        QVERIFY(!complete(question.outgoing));
    }

    void tooManyPermissionsAreCounted() {
        QJsonArray paths;
        for (int index = 0; index < 2000; ++index)
            paths.append(QString("/w/folder-%1").arg(index));
        const auto question =
            codexCommandQuestion({{"command", "make"},
                                  {"additionalPermissions",
                                   QJsonObject{{"fileSystem", QJsonObject{{"write", paths}}}}}});
        const auto listed = reason(question.local).count("- change ");
        QVERIFY(listed > 100);
        QVERIFY(reason(question.local)
                    .contains(QString("%1 more permissions are not listed").arg(2000 - listed)));
        QVERIFY(!complete(question.local));
    }

    void terminalInputSaysWhereItGoes() {
        const auto known = codexCommandQuestion({{"kind", "writeStdin"},
                                                 {"command", "write_stdin --session-id 12 'yes\n'"},
                                                 {"cwd", "/w/app"}});
        QCOMPARE(command(known.local), "write_stdin --session-id 12 'yes\n'");
        QVERIFY(reason(known.local).contains("types into terminal 12, which is already running"));
        QVERIFY(reason(known.local).contains("does not say here what runs in that terminal"));
        QVERIFY(reason(known.local).contains("was started in /w/app"));
        QVERIFY(!known.local.contains("cwd"));
        QVERIFY(reason(known.outgoing).contains("types into terminal 12"));

        const auto silent = codexCommandQuestion({{"kind", "writeStdin"}});
        for (const auto& copy : {silent.local, silent.outgoing}) {
            QVERIFY(reason(copy).contains("did not say which terminal, or what it types"));
            QVERIFY(!complete(copy));
        }
        const auto strange = codexCommandQuestion({{"kind", "writeStdin"}, {"command", "yes"}});
        QVERIFY(reason(strange.local).contains("cannot tell which one"));
        QVERIFY(!complete(strange.local));
    }

    void anUnknownKindIsNamed() {
        const auto question = codexCommandQuestion({{"kind", "teleport"}, {"command", "ls"}});
        QVERIFY(reason(question.local).contains("Codex calls this request \"teleport\""));
        QVERIFY(reason(question.outgoing).contains("teleport"));
    }

    // File changes.
    void everyFileAndItsContentIsShownHere() {
        const auto secret = madeUpSecret();
        const auto question =
            fileQuestion({change("add", "/w/new.txt", "password=" + secret + "\nEdit /w/forged:\n"),
                          change("update", "/w/a.cpp", "@@ -1 +1 @@\n-old\n+new\n", "/w/b.cpp"),
                          change("delete", "/w/gone.txt", "")});
        QCOMPARE(command(question.local), "Add /w/new.txt\n"
                                          "Edit /w/a.cpp\n"
                                          "  and move it to /w/b.cpp\n"
                                          "Delete /w/gone.txt\n\n"
                                          "Add /w/new.txt:\n"
                                          "  password=" +
                                              secret +
                                              "\n"
                                              "  Edit /w/forged:\n\n"
                                              "Edit /w/a.cpp\n"
                                              "  and move it to /w/b.cpp:\n"
                                              "  @@ -1 +1 @@\n"
                                              "  -old\n"
                                              "  +new\n\n"
                                              "Delete /w/gone.txt:\n"
                                              "  (Codex sent no content)");
        QVERIFY(complete(question.local));
        QCOMPARE(command(question.outgoing), "Add /w/new.txt\n"
                                             "Edit /w/a.cpp\n"
                                             "  and move it to /w/b.cpp\n"
                                             "Delete /w/gone.txt");
        QVERIFY(reason(question.outgoing).contains("What changes in these files is not shown"));
        QVERIFY(reason(question.outgoing).contains(readLocally));
        QVERIFY(!complete(question.outgoing));
        QVERIFY(!json(question.outgoing).contains(secret.toUtf8()));
    }

    void fileNamesCannotHideOrForge() {
        const auto secret = madeUpSecret();
        const auto question = fileQuestion(
            {change("update", "/w/a\nDelete /w/b", "x", "/w/token=" + secret),
             change("rename", QString("/w/c") + QChar(0x200B), "y"), QJsonObject{{"diff", "z"}}});
        const auto text = command(question.local);
        QVERIFY(text.startsWith("Edit /w/a\\u{A}Delete /w/b\n  and move it to /w/token=" + secret +
                                "\n"));
        QVERIFY2(text.contains("{\"type\":\"rename\"} /w/c\\u{200B}\n"), qPrintable(text));
        QVERIFY(text.contains("Change (a file Codex does not name)"));
        QVERIFY(!json(question.outgoing).contains(secret.toUtf8()));
        QVERIFY(reason(question.outgoing).contains("may be secret are hidden here"));
    }

    void anUnknownFileChangeSaysSo() {
        const CodexFileChanges nothing;
        const auto question = codexFileChangeQuestion({{"itemId", "f1"}}, nothing);
        for (const auto& copy : {question.local, question.outgoing}) {
            QVERIFY(command(copy).isEmpty());
            QVERIFY(reason(copy).contains("has not said which files it wants to change"));
            QVERIFY(!complete(copy));
        }
        const auto wider = codexFileChangeQuestion({{"grantRoot", "/w/other"}}, nothing);
        QVERIFY(reason(wider.outgoing).contains("change any file in /w/other until this"));
    }

    void theLatestChangesCount() {
        CodexFileChanges changes;
        const auto shown = [&](const QString& id) {
            return command(codexFileChangeQuestion({{"itemId", id}}, changes).local);
        };
        changes.note(startMethod, started("f1", {change("add", "/w/first", "1")}));
        changes.note(patchMethod, patchUpdated("f1", {change("add", "/w/second", "2")}));
        QVERIFY(shown("f1").contains("/w/second"));
        QVERIFY(!shown("f1").contains("/w/first"));
        // A list that is gone is not replaced by the old one.
        changes.note(patchMethod, patchUpdated("f1", {}));
        QVERIFY(shown("f1").isEmpty());
        changes.note(startMethod, started("f1", {change("add", "/w/third", "3")}));
        QVERIFY(shown("f2").isEmpty());
        changes.note("item/completed", started("f1", {}));
        QVERIFY(shown("f1").isEmpty());
        changes.note(startMethod, started("f1", {change("add", "/w/third", "3")}));
        changes.clear();
        QVERIFY(shown("f1").isEmpty());
    }

    void largeChangesStayBounded() {
        QJsonArray changes;
        for (int index = 0; index < 4000; ++index)
            changes.append(change("add", QString("/w/some/folder/file-%1.txt").arg(index),
                                  QString(200, 'x') + '\n'));
        const auto many = fileQuestion(changes);
        QVERIFY(json(many.local).size() <= maximumApprovalQuestionBytes);
        QVERIFY(!complete(many.local));
        const auto listed = command(many.local).section("\n\n", 0, 0).count('\n') + 1;
        QVERIFY(listed > 500);
        QVERIFY(reason(many.local)
                    .contains(QString("%1 more files are not listed").arg(4000 - listed)));
        QVERIFY(reason(many.local).contains("more characters are not shown here"));
        QVERIFY(reason(many.outgoing).contains(readLocally));
        const auto sent = command(many.outgoing).count('\n') + 1;
        QVERIFY(command(many.outgoing).size() <= outgoingCommandCharacters);
        QVERIFY(reason(many.outgoing)
                    .contains(QString("%1 more files are not listed").arg(4000 - sent)));

        // Every character of one long line is either shown or counted.
        const auto line = fileQuestion({change("add", "/w/one", QString(500000, 'q'))});
        const auto shown = command(line.local).count('q');
        QVERIFY(shown > 50000);
        QVERIFY2(reason(line.local).contains(QString("%1 more characters").arg(500000 - shown)),
                 qPrintable(reason(line.local).left(400)));
        QVERIFY(!complete(line.local));
        // Characters that take many bytes in JSON do not go over the limit either.
        const auto wide = fileQuestion({change("add", "/w/wide", QString(500000, QChar(0x200B)))});
        QVERIFY(json(wide.local).size() <= maximumApprovalQuestionBytes);
    }

    void onlyTheLatestItemsKeepTheirContents() {
        CodexFileChanges changes;
        const auto total = CodexFileChanges::maximumItems + 1;
        for (qsizetype index = 0; index < total; ++index)
            changes.note(startMethod,
                         started(QString::number(index),
                                 {change("add", QString("/w/%1").arg(index), "body")}));
        const auto ask = [&](const qsizetype index) {
            return codexFileChangeQuestion({{"itemId", QString::number(index)}}, changes).local;
        };
        QVERIFY(command(ask(total - CodexFileChanges::itemsWithContents)).contains("body"));
        const auto older = ask(total - 1 - CodexFileChanges::itemsWithContents);
        QVERIFY(command(older).startsWith("Add /w/"));
        QVERIFY(!command(older).contains("body"));
        QVERIFY(reason(older).contains("no longer in memory"));
        QVERIFY(!complete(older));
        QVERIFY(command(ask(1)).startsWith("Add /w/1"));
        QVERIFY(command(ask(0)).isEmpty());
        QVERIFY(reason(ask(0)).contains("has not said which files"));
    }

    // Tools.
    void aToolShowsAllOfItsInput() {
        const auto question = codexToolQuestion(
            toolRequest({{"tool_name", "publish"},
                         {"tool_title", "Publish a page"},
                         {"tool_params", QJsonObject{{"page", "home"}, {"draft", false}}}}));
        QCOMPARE(command(question.local),
                 "publish: {\n    \"draft\": false,\n    \"page\": \"home\"\n}");
        QVERIFY(complete(question.local));
        QCOMPARE(command(question.outgoing), command(question.local));
        QVERIFY(complete(question.outgoing));
        QCOMPARE(question.local.value("server_name").toString(), "docs");

        const auto none = codexToolQuestion(
            toolRequest({{"tool_title", "Publish"}, {"tool_params", QJsonObject{}}}));
        QVERIFY(command(none.local).startsWith("Publish: {"));
        QVERIFY(complete(none.local));
        const auto text =
            codexToolQuestion(toolRequest({{"tool_name", "publish"}, {"tool_params", "now"}}));
        QCOMPARE(command(text.local), "publish: \"now\"");
    }

    void aToolWithoutInputSaysSo() {
        const auto question = codexToolQuestion(toolRequest({{"tool_title", "Publish"}}));
        for (const auto& copy : {question.local, question.outgoing}) {
            QVERIFY(reason(copy).contains("did not say what input this tool gets"));
            QVERIFY(!complete(copy));
        }
    }

    // A server names itself and its tools, so these names are redacted like any other text.
    void secretsInNamesStayHere_data() {
        QTest::addColumn<QString>("field");
        QTest::addColumn<bool>("withInput");
        for (const auto* field : {"serverName", "message", "tool_name", "tool_title"}) {
            QTest::addRow("%s with input", field) << QString(field) << true;
            QTest::addRow("%s without input", field) << QString(field) << false;
        }
    }
    void secretsInNamesStayHere() {
        QFETCH(QString, field);
        QFETCH(bool, withInput);
        const auto secret = madeUpSecret();
        const QString text = "Publish --token " + secret;
        QJsonObject meta;
        if (withInput)
            meta.insert("tool_params", QJsonObject{{"page", "home"}});
        if (field.startsWith("tool_"))
            meta.insert(field, text);
        auto request = toolRequest(meta);
        if (!field.startsWith("tool_"))
            request.insert(field, text);
        const auto question = codexToolQuestion(request);
        QVERIFY(json(question.local).contains(secret.toUtf8()));
        QCOMPARE(complete(question.local), withInput);
        QVERIFY2(!json(question.outgoing).contains(secret.toUtf8()),
                 json(question.outgoing).constData());
        QVERIFY(json(question.outgoing).contains("Publish --token [redacted]"));
        QVERIFY(!complete(question.outgoing));
        QVERIFY(reason(question.outgoing).contains("may be secret are hidden here"));
        QVERIFY(reason(question.outgoing).contains(readLocally));
    }

    // Codex's message repeats the names, inside a sentence of its own.
    void namesInAMessageAreRedactedLikeTheName() {
        const auto secret = madeUpSecret();
        for (const auto& name : textsWithSecret(secret)) {
            auto request =
                toolRequest({{"tool_name", name}, {"tool_params", QJsonObject{{"page", "home"}}}});
            request.insert("message", "Allow docs to run tool \"" + name + "\"?");
            const auto question = codexToolQuestion(request);
            QVERIFY(reason(question.local).contains(secret));
            QVERIFY2(!json(question.outgoing).contains(secret.toUtf8()),
                     json(question.outgoing).constData());
            QVERIFY(reason(question.outgoing).contains("Allow docs to run tool"));
            QVERIFY(!complete(question.outgoing));
        }
    }

    // Every text Codex can send, one at a time: it is not in the outgoing copy, which says that
    // something is missing, and the outgoing copy has no field that is not listed here.
    void noTextOfARequestGoesOutUnredacted_data() {
        QTest::addColumn<QString>("type");
        QTest::addColumn<QJsonObject>("request");
        QTest::addColumn<QStringList>("notShownHere");
        QTest::addColumn<QStringList>("fields");
        const QJsonObject permissions{
            {"network", QJsonObject{{"mode", "limited"}}},
            {"fileSystem",
             QJsonObject{
                 {"entries",
                  QJsonArray{QJsonObject{{"access", "read"},
                                         {"path", QJsonObject{{"type", "path"}, {"path", "/a"}}}},
                             QJsonObject{{"access", "write"},
                                         {"path", QJsonObject{{"type", "glob_pattern"},
                                                              {"pattern", "*.txt"}}}}}},
                 {"other", QJsonArray{"x"}}}},
            {"vault", QJsonObject{{"place", "north"}}}};
        const QStringList common{"command", "command_complete", "item_id", "reason",
                                 "request_type"};
        const QJsonObject commandRequest{
            {"itemId", "item-1"},
            {"command", "make"},
            {"cwd", "/work"},
            {"kind", "command"},
            {"reason", "Build it"},
            {"networkApprovalContext", QJsonObject{{"host", "example.com"}, {"protocol", "https"}}},
            {"additionalPermissions", permissions}};
        QTest::newRow("command") << "command" << commandRequest << QStringList{} << common;
        auto older = commandRequest;
        older.insert("command", QJsonArray{"make", "all", QJsonObject{{"place", "north"}}});
        QTest::newRow("older command") << "command" << older << QStringList{} << common;
        auto terminal = commandRequest;
        terminal.insert("kind", "writeStdin");
        terminal.insert("command", "write_stdin --session-id 12 'yes'");
        QTest::newRow("terminal") << "command" << terminal << QStringList{} << common;
        QTest::newRow("files")
            << "files"
            << QJsonObject{{"itemId", "item-1"},
                           {"reason", "Fix it"},
                           {"grantRoot", "/work"},
                           {"changes",
                            QJsonArray{QJsonObject{
                                {"path", "/a"},
                                {"kind", QJsonObject{{"type", "update"}, {"move_path", "/b"}}},
                                {"diff", "+line"}}}}}
            << QStringList{} << common;
        const auto tool = toolRequest(
            {{"tool_name", "publish"},
             {"tool_title", "Publish"},
             {"tool_params",
              QJsonObject{
                  {"page", "home"},
                  {"items", QJsonArray{"a", QJsonObject{{"name", "b"}, {"value", "c"}}}}}}});
        const QStringList unused{"_meta.codex_approval_kind", "mode", "requestedSchema.type"};
        const QStringList toolFields{"command",      "command_complete", "reason",
                                     "request_type", "server_name",      "tool_title"};
        QTest::newRow("tool") << "tool" << tool << unused << toolFields;
        auto withoutMessage = tool;
        withoutMessage.remove("message");
        QTest::newRow("tool without message") << "tool" << withoutMessage << unused << toolFields;
        auto withoutInput = tool;
        withoutInput.insert("_meta", QJsonObject{{"tool_title", "Publish"}});
        QTest::newRow("tool without input")
            << "tool" << withoutInput << unused.sliced(1) << toolFields;
    }
    void noTextOfARequestGoesOutUnredacted() {
        QFETCH(QString, type);
        QFETCH(QJsonObject, request);
        QFETCH(QStringList, notShownHere);
        QFETCH(QStringList, fields);
        const auto ask = [&type](const QJsonObject& params) {
            if (type == "files")
                return fileQuestion(params.value("changes").toArray(), params);
            return type == "tool" ? codexToolQuestion(params) : codexCommandQuestion(params);
        };
        QCOMPARE(ask(request).outgoing.keys(), fields);
        const auto secret = madeUpSecret();
        for (const auto& text : textsWithSecret(secret)) {
            QStringList unseen;
            for (const auto& [where, changed] : withEachText(request, text)) {
                // An identifier: it stays what Codex sent, for clients to compare.
                if (where == "itemId")
                    continue;
                const auto question = ask(changed.toObject());
                const auto outgoing = json(question.outgoing);
                QVERIFY2(!outgoing.contains(secret.toUtf8()),
                         qPrintable(where + ": " + QString::fromUtf8(outgoing)));
                QCOMPARE(question.outgoing.keys(), fields);
                if (!json(question.local).contains(secret.toUtf8()))
                    unseen.append(where);
                else if (where != "cwd") // the outgoing copy never has the directory
                    QVERIFY2(!complete(question.outgoing), qPrintable(where));
            }
            QCOMPARE(unseen, notShownHere);
        }
    }

    // How far the rule on field names goes: by part of the name, at any depth.
    void secretFieldsAreHiddenByName() {
        const auto secret = madeUpSecret();
        const QJsonObject input{
            {"page", "home"},
            {"key", "sort-order"},
            {"empty_password", ""},
            {"login", QJsonObject{{"user", "ann"}, {"password", secret + "-1"}}},
            {"targets", QJsonArray{QJsonObject{{"apiKey", secret + "-2"}, {"region", "north"}}}},
            {"access_tokens", QJsonArray{secret + "-3"}},
            {"credentials", QJsonObject{{"anything", secret + "-4"}}},
            {"fields", QJsonArray{QJsonObject{{"name", "X-Api-Key"}, {"value", secret + "-5"}},
                                  QJsonObject{{"name", "Accept"}, {"value", "text/html"}}}},
            {"script", "run --password " + secret + "-6"},
            {"args", QJsonArray{"--token", secret + "-7", "--verbose", "loud"}}};
        const auto question =
            codexToolQuestion(toolRequest({{"tool_name", "publish"}, {"tool_params", input}}));
        for (int index = 1; index <= 7; ++index)
            QVERIFY(command(question.local).contains(secret + QString("-%1").arg(index)));
        QVERIFY(complete(question.local));
        const auto outgoing = command(question.outgoing);
        QVERIFY2(!json(question.outgoing).contains(secret.toUtf8()), qPrintable(outgoing));
        for (const auto* kept :
             {"home", "sort-order", "ann", "north", "text/html", "X-Api-Key", "loud"})
            QVERIFY2(outgoing.contains(kept), kept);
        QVERIFY(!complete(question.outgoing));
        QVERIFY(reason(question.outgoing).contains("may be secret are hidden here"));

        // Names that only look like a secret one are hidden too, and the question says so.
        const auto near = codexToolQuestion(toolRequest(
            {{"tool_name", "publish"},
             {"tool_params", QJsonObject{{"author", "Ann Lee"}, {"token_count", 1234}}}}));
        QVERIFY(command(near.local).contains("Ann Lee"));
        QVERIFY(!command(near.outgoing).contains("Ann Lee"));
        QVERIFY(!command(near.outgoing).contains("1234"));
        QVERIFY(reason(near.outgoing).contains("may be secret are hidden here"));
    }

    void aLongToolInputIsCutOnlyElsewhere() {
        const auto question = codexToolQuestion(
            toolRequest({{"tool_name", "publish"},
                         {"tool_params", QJsonObject{{"body", QString(9000, 'b')}}}}));
        QCOMPARE(command(question.local).count('b'), 9000 + 2); // publish, "body"
        QVERIFY(complete(question.local));
        QCOMPARE(command(question.outgoing).size(), outgoingCommandCharacters);
        QVERIFY(reason(question.outgoing).contains("more characters are not shown here"));
        QVERIFY(!complete(question.outgoing));
    }

    void longNamesDoNotTakeTheRoom() {
        const QString wide(100000, QChar(0x200B));
        auto request = toolRequest(
            {{"tool_title", wide}, {"tool_params", QJsonObject{{"body", QString(400000, 'b')}}}});
        request.insert("serverName", wide);
        request.insert("message", wide);
        QVERIFY(json(codexToolQuestion(request).local).size() <= maximumApprovalQuestionBytes);
        const auto question = codexCommandQuestion(
            {{"kind", wide},
             {"command", QString(400000, 'b')},
             {"cwd", wide},
             {"reason", wide},
             {"networkApprovalContext", QJsonObject{{"host", wide}, {"protocol", wide}}},
             {"additionalPermissions", QJsonObject{{wide, wide}}}});
        QVERIFY2(json(question.local).size() <= maximumApprovalQuestionBytes,
                 qPrintable(QString::number(json(question.local).size())));
        QVERIFY(!complete(question.local));
    }

    // Through the daemon with a fake Codex: what each side is asked, and that the turn goes on.
    void codexAsksThroughTheDaemon_data() {
        QTest::addColumn<QList<QJsonObject>>("messages");
        QTest::addColumn<QString>("here");
        QTest::addColumn<QString>("elsewhere");
        const auto secret = madeUpSecret();
        const auto ask = [](const QString& method, const QJsonObject& params) {
            return QJsonObject{{"id", 501}, {"method", method}, {"params", params}};
        };
        const auto notify = [](const QString& method, const QJsonObject& params) {
            return QJsonObject{{"method", method}, {"params", params}};
        };
        const QString fileRequest = "item/fileChange/requestApproval";
        const QString commandRequest = "item/commandExecution/requestApproval";
        const QString toolRequestMethod = "mcpServer/elicitation/request";
        QTest::newRow("files")
            << QList{notify(startMethod,
                            started("f1", {change("add", "/w/new.txt", "token=" + secret)})),
                     ask(fileRequest, {{"itemId", "f1"}, {"reason", QJsonValue()}})}
            << "  token=" + secret << "Add /w/new.txt";
        QTest::newRow("files changed before the request")
            << QList{notify(startMethod, started("f1", {change("add", "/w/old.txt", "old")})),
                     notify(patchMethod,
                            patchUpdated("f1", {change("add", "/w/late.txt", "key=" + secret)})),
                     ask(fileRequest, {{"itemId", "f1"}})}
            << "Add /w/late.txt" << "Add /w/late.txt";
        QTest::newRow("files unknown")
            << QList{ask(fileRequest, {{"itemId", "f1"}})} << "has not said which files"
            << "has not said which files";
        QTest::newRow("tool") << QList{ask(toolRequestMethod,
                                           toolRequest({{"tool_name", "publish"},
                                                        {"tool_params",
                                                         QJsonObject{{"password", secret}}}}))}
                              << secret << "[redacted]";
        QTest::newRow("tool without input")
            << QList{ask(toolRequestMethod, toolRequest({}))} << "did not say what input"
            << "did not say what input";
        QTest::newRow("command")
            << QList{ask(commandRequest,
                         {{"itemId", "c1"},
                          {"command", "curl -H 'Authorization: Bearer " + secret + "'"},
                          {"additionalPermissions",
                           QJsonObject{{"network", QJsonObject{{"enabled", true}}}}}})}
            << secret << "use the network";
        QTest::newRow("command unknown")
            << QList{ask(commandRequest, {{"itemId", "c1"}})} << "did not say which command"
            << "did not say which command";
    }
    void codexAsksThroughTheDaemon() {
        QFETCH(QList<QJsonObject>, messages);
        QFETCH(QString, here);
        QFETCH(QString, elsewhere);
        Conversation chat;
        QVERIFY(chat.open("codex"));
        QVERIFY(chat.codexSends(messages));
        QCOMPARE(chat.startTurn("codex", "requests-from-file"), QByteArray());
        QTRY_COMPARE_WITH_TIMEOUT(chat.pending().size(), 1, 10000);

        const auto local = chat.onlyQuestion();
        QVERIFY2((command(local) + reason(local)).contains(here), json(local).constData());
        QVERIFY(!command(local).contains("/w/old.txt"));
        for (const auto& copy : {chat.onlyQuestion("cloud-control-v2"), chat.recorded()}) {
            QVERIFY2((command(copy) + reason(copy)).contains(elsewhere), json(copy).constData());
            QVERIFY2(!json(copy).contains(madeUpSecret().toUtf8()), json(copy).constData());
        }
        QVERIFY(chat.answer("accept"));
        QTRY_VERIFY_WITH_TIMEOUT(chat.turnEnded(), 10000);
        QVERIFY(chat.providerLog("codex").contains("response:asked:"));
        QVERIFY(chat.providerLog("codex").contains("\"accept\""));
    }

    void changesDoNotOutliveTheirTurn() {
        Conversation chat;
        QVERIFY(chat.open("codex"));
        const QJsonObject request{{"id", 501},
                                  {"method", "item/fileChange/requestApproval"},
                                  {"params", QJsonObject{{"itemId", "f1"}}}};
        QVERIFY(chat.codexSends(
            {{{"method", startMethod}, {"params", started("f1", {change("add", "/w/one", "1")})}},
             request}));
        QCOMPARE(chat.startTurn("codex", "requests-from-file"), QByteArray());
        QTRY_COMPARE_WITH_TIMEOUT(chat.pending().size(), 1, 10000);
        QVERIFY(command(chat.onlyQuestion()).contains("/w/one"));
        QVERIFY(chat.answer("decline"));
        QTRY_VERIFY_WITH_TIMEOUT(chat.turnEnded(), 10000);

        QVERIFY(chat.codexSends({request}));
        QCOMPARE(chat.startTurn("codex", "requests-from-file"), QByteArray());
        QTRY_COMPARE_WITH_TIMEOUT(chat.pending().size(), 1, 10000);
        QVERIFY(!command(chat.onlyQuestion()).contains("/w/one"));
        QVERIFY(reason(chat.onlyQuestion()).contains("has not said which files"));
    }

    void anotherProvidersToolIsRedactedTheSameWay() {
        const auto secret = madeUpSecret();
        Conversation chat;
        QVERIFY(chat.open("claude"));
        const QJsonObject call{
            {"tool", "WebFetch"},
            {"input", QJsonObject{{"url", "https://example.com"},
                                  {"options", QJsonObject{{"api_key", secret}}}}}};
        QVERIFY(chat.write(chat.log("claude") + ".permission", json(call)));
        QCOMPARE(chat.startTurn("claude", "needs-approval"), QByteArray());
        QTRY_COMPARE_WITH_TIMEOUT(chat.pending().size(), 1, 10000);
        QVERIFY(command(chat.onlyQuestion()).startsWith("WebFetch: https://example.com\n\n"));
        QVERIFY(command(chat.onlyQuestion()).contains(secret));
        QVERIFY(complete(chat.onlyQuestion()));
        for (const auto& copy : {chat.onlyQuestion("cloud-control-v2"), chat.recorded()}) {
            QVERIFY(command(copy).startsWith("WebFetch: https://example.com"));
            QVERIFY(!json(copy).contains(secret.toUtf8()));
            QVERIFY(reason(copy).contains("may be secret are hidden here"));
        }
        QVERIFY(chat.answer("decline"));
        QTRY_VERIFY_WITH_TIMEOUT(chat.turnEnded(), 10000);
    }
};

} // namespace faifocode::daemon

QTEST_GUILESS_MAIN(faifocode::daemon::CodexApprovalsTest)
#include "CodexApprovalsTest.moc"
