// What a person reads before a command runs: the exact copy for this machine and SSH, and the
// redacted one that the journal, the relay and phones get.
#include "runtime/ApprovalQuestion.h"
#include "ApprovalLeaves.h"
#include "FakeCodex.h"
#include "LocalJobSupport.h"
#include "TaskCommands.h"
#include "VisibleText.h"
#include "cloud/CloudEventProjection.h"
#include "ipc/LocalIpcServer.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/ApprovalBroker.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

namespace faifocode::daemon {
namespace {

QByteArray json(const QJsonObject& object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QJsonObject shellExecution(const QString& command, const QJsonObject& environment = {}) {
    return {{"shell_command", command}, {"cwd", "/work/app"}, {"env_delta", environment}};
}

ApprovalQuestion processQuestion(const QJsonObject& execution, const QString& title = "Run tests") {
    return managedTaskQuestion({{"task_id", "t-1"}, {"kind", "process"}, {"title", title}},
                               execution, false);
}

QString withoutControls(QString text) {
    text.removeIf([](const QChar unit) { return unit.category() == QChar::Other_Control; });
    return text;
}

QJsonObject request(const QString& type, const QJsonObject& payload, const QString& owner = {}) {
    QJsonObject result{{"protocol_version", protocol::currentVersion},
                       {"message_id", QUuid::createUuid().toString()},
                       {"message_type", type},
                       {"sent_at", protocol::timestamp()},
                       {"payload", payload}};
    if (!owner.isEmpty()) {
        result.insert("session_id", owner);
        result.insert("session_generation", 1);
    }
    return result;
}

// A client of the local socket that keeps the events it is sent.
class Client final {
  public:
    explicit Client(const LocalIpcServer& server) {
        socket_.connectToServer(server.fullServerName());
        socket_.waitForConnected(3000);
    }
    QJsonObject call(const QJsonObject& request) {
        socket_.write(protocol::encodeFrame(request));
        socket_.flush();
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < 6000) {
            read();
            for (qsizetype index = 0; index < frames_.size(); ++index)
                if (frames_.at(index).value("correlation_id") == request.value("message_id"))
                    return frames_.takeAt(index).value("payload").toObject();
            QTest::qWait(10);
        }
        return {};
    }
    QList<QJsonObject> approvals() {
        read();
        QList<QJsonObject> found;
        for (const auto& frame : std::as_const(frames_)) {
            const auto payload = frame.value("payload").toObject();
            if (payload.value("event_type") == "approval.requested")
                found.append(payload.value("data").toObject());
        }
        return found;
    }

  private:
    void read() {
        buffer_.append(socket_.readAll());
        while (buffer_.size() >= 4) {
            const auto length = (quint32(uchar(buffer_[0])) << 24) |
                                (quint32(uchar(buffer_[1])) << 16) |
                                (quint32(uchar(buffer_[2])) << 8) | quint32(uchar(buffer_[3]));
            if (buffer_.size() < qsizetype(length) + 4)
                break;
            frames_.append(QJsonDocument::fromJson(buffer_.mid(4, length)).object());
            buffer_.remove(0, length + 4);
        }
    }

    QLocalSocket socket_;
    QByteArray buffer_;
    QList<QJsonObject> frames_;
};

} // namespace

class ApprovalQuestionTest final : public QObject {
    Q_OBJECT
  private slots:
    void visibleTextWritesWhatNobodyWouldSee_data() {
        QTest::addColumn<QString>("source");
        QTest::addColumn<QString>("kept");
        QTest::addColumn<QString>("oneLine");
        const auto row = [](const char* name, const QString& source, const QString& kept,
                            const QString& oneLine) {
            QTest::newRow(name) << source << kept << oneLine;
        };
        row("plain", "ls -la", "ls -la", "ls -la");
        row("lines", "a\n\tb", "a\n\tb", "a\\u{A}\\u{9}b");
        row("carriage return", "a\rb", "a\\u{D}b", "a\\u{D}b");
        row("escape", QString("a") + QChar(0x1B) + "[2K", "a\\u{1B}[2K", "a\\u{1B}[2K");
        row("bidirectional", QString("a") + QChar(0x202E) + "b", "a\\u{202E}b", "a\\u{202E}b");
        row("zero width", QString("a") + QChar(0x200B) + "b", "a\\u{200B}b", "a\\u{200B}b");
        row("no-break space", QString("a") + QChar(0xA0) + "b", "a\\u{A0}b", "a\\u{A0}b");
        row("blank letter", QString("a") + QChar(0x3164) + "b", "a\\u{3164}b", "a\\u{3164}b");
        row("tag", QString("a") + QString::fromUcs4(U"\U000E0041", 1), "a\\u{E0041}",
            "a\\u{E0041}");
        row("lone surrogate", QString("a") + QChar(0xD800), "a\\u{D800}", "a\\u{D800}");
        row("a code in the source", "a\\u{202E}b", "a\\u{5C}u{202E}b", "a\\u{5C}u{202E}b");
        const auto letters = QString::fromUtf8("cài đặt 🟢");
        row("letters", letters, letters, letters);
    }
    void visibleTextWritesWhatNobodyWouldSee() {
        QFETCH(QString, source);
        QFETCH(QString, kept);
        QFETCH(QString, oneLine);
        QCOMPARE(visibleText(source), kept);
        QCOMPARE(visibleText(source, VisibleLines::Escaped), oneLine);
    }

    void visiblePrefixNeverCutsInsideACharacter() {
        const auto green = QString::fromUtf8("🟢");
        auto shown = visiblePrefix("ab" + green, 3);
        QCOMPARE(shown.text, "ab");
        QCOMPARE(shown.omitted, 2);
        shown = visiblePrefix(QString("ab") + QChar(0x202E) + "c", 6);
        QCOMPARE(shown.text, "ab");
        QCOMPARE(shown.omitted, 2);
        // The size inside JSON, as the document writer counts it.
        const auto text = QString::fromUtf8("a\"\\\n\té€🟢") + QChar(0x202E);
        const auto written = visibleText(text);
        const auto bytes =
            QJsonDocument(QJsonArray{written}).toJson(QJsonDocument::Compact).size() - 4;
        QCOMPARE(visiblePrefix(text, bytes, VisibleLimit::JsonBytes).omitted, 0);
        QVERIFY(visiblePrefix(text, bytes - 1, VisibleLimit::JsonBytes).omitted > 0);
    }

    void extentNoteCountsWhatIsThereToRead() {
        QCOMPARE(textExtentNote(u"npm test"), QString());
        QCOMPARE(textExtentNote(u"a\nb"), "2 lines, 3 characters.");
        QCOMPARE(textExtentNote(QString(301, 'x')), "301 characters.");
        const auto blank = textExtentNote(QString("a") + QString(60, '\n') + "b");
        QVERIFY2(blank.contains("61 lines") && blank.contains("59 blank lines in a row"),
                 qPrintable(blank));
        // A line of spaces is blank too.
        QVERIFY(textExtentNote(u"a\n  \n \n   \nb").contains("3 blank lines in a row"));
        const auto wide = textExtentNote("a" + QString(200, ' ') + "b");
        QVERIFY2(wide.contains("200 spaces in a row"), qPrintable(wide));
    }

    // Cause: line breaks were removed, so separate commands read as one.
    void aLocalQuestionKeepsTheLinesOfTheCommand() {
        const QString command = "echo one\necho two # note\nrm -r build";
        const auto question = processQuestion(shellExecution(command));
        QCOMPARE(question.local.value("command").toString(), command);
        QVERIFY(question.local.value("command_complete").toBool());
        QCOMPARE(question.local.value("cwd").toString(), "/work/app");
        QCOMPARE(question.outgoing.value("command").toString(), command);
        QVERIFY(question.outgoing.value("command_complete").toBool());
    }

    // Cause: a command was cut at 4096 characters without a sign.
    void aLongCommandIsWholeLocallyAndMarkedElsewhere() {
        const QString command = QString("x").repeated(5000) + "; last-command";
        const auto question = processQuestion(shellExecution(command));
        QCOMPARE(question.local.value("command").toString(), command);
        QVERIFY(question.local.value("command_complete").toBool());
        const auto shown = question.outgoing.value("command").toString();
        QCOMPARE(shown.size(), 4096);
        QVERIFY(!question.outgoing.value("command_complete").toBool(true));
        const auto reason = question.outgoing.value("reason").toString();
        QVERIFY2(reason.contains(QString("%1 more characters").arg(command.size() - 4096)),
                 qPrintable(reason));
        QVERIFY(reason.contains("Read all of it in FaifoCode"));
        QVERIFY(!question.local.value("reason").toString().contains("not shown"));
    }

    // Cause: the environment the command gets was not mentioned.
    void environmentChangesAreNamedEverywhereAndExactLocally() {
        const QJsonObject environment{
            {"API_TOKEN", "t0p-secret-value"}, {"MODE", "a\nb"}, {"PATH", QJsonValue::Null}};
        const auto question = processQuestion(shellExecution("deploy", environment));
        QCOMPARE(question.local.value("environment").toArray(),
                 (QJsonArray{QJsonObject{{"name", "API_TOKEN"}, {"value", "t0p-secret-value"}},
                             QJsonObject{{"name", "MODE"}, {"value", "a\\u{A}b"}},
                             QJsonObject{{"name", "PATH"}, {"removed", true}}}));
        for (const auto& copy : {question.local, question.outgoing}) {
            const auto reason = copy.value("reason").toString();
            QVERIFY2(reason.contains("It sets these environment variables: API_TOKEN, MODE. "
                                     "It removes: PATH."),
                     qPrintable(reason));
        }
        QVERIFY(!question.outgoing.contains("environment"));
        QVERIFY(!json(question.outgoing).contains("t0p-secret-value"));
    }

    // Cause: parts taken out of the command were not mentioned, and the local card lost them too.
    void hiddenPartsAreExactLocallyAndMarkedElsewhere() {
        // Put together here: written out, the secret scan takes the line for a real header.
        const auto value = QString("made-up-%1").arg("value");
        const auto command =
            QString("curl -H 'Authorization: Bearer %1' https://example.test").arg(value);
        const auto question = processQuestion(shellExecution(command));
        QCOMPARE(question.local.value("command").toString(), command);
        QVERIFY(!json(question.outgoing).contains(value.toUtf8()));
        QVERIFY(!question.outgoing.value("command_complete").toBool(true));
        QVERIFY(question.outgoing.value("reason").toString().contains("may be secret are hidden"));
        // A value the environment sets is taken out of the command as it was before.
        const auto repeated =
            processQuestion(shellExecution("login hunter22", {{"PASS", "hunter22"}}));
        QCOMPARE(repeated.local.value("command").toString(), "login hunter22");
        QCOMPARE(repeated.outgoing.value("command").toString(), "login [redacted]");
        QVERIFY(!repeated.outgoing.value("command_complete").toBool(true));
    }

    // Cause: characters that change how the rest reads were passed on or dropped silently.
    void invisibleCharactersAreWrittenOut() {
        const QString command = QString("echo a") + QChar(0x202E) + "b" + QChar(0x200B) + "\rc";
        const auto question =
            processQuestion(shellExecution(command), QString("T") + QChar(0x202E));
        for (const auto& copy : {question.local, question.outgoing}) {
            QCOMPARE(copy.value("command").toString(), "echo a\\u{202E}b\\u{200B}\\u{D}c");
            QCOMPARE(copy.value("title").toString(), "T\\u{202E}");
            QVERIFY(!copy.value("reason").toString().contains(QChar(0x202E)));
        }
    }

    void argumentsAreShownAsAList() {
        const auto question = processQuestion(
            {{"argv", QJsonArray{"rm", "a b", "c"}}, {"cwd", "/w"}, {"env_delta", QJsonObject{}}});
        QCOMPARE(question.local.value("command").toString(), "[\"rm\",\"a b\",\"c\"]");
        QCOMPARE(question.outgoing.value("command"), question.local.value("command"));
        QVERIFY(question.outgoing.value("command_complete").toBool());
    }

    // As a list, an option and its value are two entries.
    void argumentsAreRedactedOneByOne() {
        const QString secret = "made-up-" + QString::number(918273645);
        const auto question = processQuestion(
            {{"argv", QJsonArray{"deploy", "--token", secret + "-1", "in " + secret + "-2", "c"}},
             {"cwd", "/w"},
             {"env_delta", QJsonObject{{"PLACE", secret + "-2"}}}});
        QVERIFY(question.local.value("command").toString().contains(secret + "-1"));
        QVERIFY(question.local.value("command_complete").toBool());
        QCOMPARE(question.outgoing.value("command").toString(),
                 R"(["deploy","--token","[redacted]","in [redacted]","c"])");
        QVERIFY(!json(question.outgoing).contains(secret.toUtf8()));
        QVERIFY(!question.outgoing.value("command_complete").toBool(true));
    }

    void aToolNameIsRedactedToo() {
        const QString secret = "made-up-" + QString::number(918273645);
        const auto question =
            toolCallQuestion("Run --token " + secret, {{"command", "ls"}}, {{"reason", "Look"}});
        QVERIFY(question.local.value("command").toString().contains(secret));
        QCOMPARE(question.outgoing.value("command").toString(), "Run --token [redacted]: ls");
        QVERIFY(!question.outgoing.value("command_complete").toBool(true));
    }

    // The agent writes the title, and the question repeats it.
    void aTitleIsRedactedToo() {
        const QString secret = "made-up-" + QString::number(918273645);
        const auto question = processQuestion(shellExecution("make", {{"PLACE", secret}}),
                                              "Deploy to " + secret + " now");
        QCOMPARE(question.local.value("title").toString(), "Deploy to " + secret + " now");
        QCOMPARE(question.outgoing.value("title").toString(), "Deploy to [redacted] now");
        QVERIFY(question.outgoing.value("reason").toString().startsWith(
            "Run in the background: Deploy to [redacted] now?"));
        QVERIFY(!json(question.outgoing).contains(secret.toUtf8()));
        QVERIFY(!question.outgoing.value("command_complete").toBool(true));
    }

    // Every text of a job and of a tool call, one at a time. The outgoing copy has no field that
    // is not listed here.
    void noTextOfAJobOrToolCallGoesOutUnredacted_data() {
        QTest::addColumn<QJsonObject>("source");
        QTest::addColumn<QStringList>("fields");
        const QStringList job{"background_task", "command", "command_complete", "cwd", "reason",
                              "task_id",         "title"};
        const auto source = [](const QString& kind, const QJsonObject& execution) {
            return QJsonObject{{"title", "Run it"}, {"kind", kind}, {"execution", execution}};
        };
        QTest::newRow("shell") << source("process", shellExecution("make", {{"PLACE", "north"}}))
                               << job;
        QTest::newRow("arguments") << source("process", {{"argv", QJsonArray{"make", "all"}},
                                                         {"cwd", "/w"},
                                                         {"env_delta", QJsonObject{}}})
                                   << job;
        QTest::newRow("agent") << source("agent", {{"prompt", "Read it"},
                                                   {"provider", "codex"},
                                                   {"model", "m"},
                                                   {"effort", "high"},
                                                   {"cwd", "/w"}})
                               << job;
        QTest::newRow("github") << source("github", {{"host", "example.com"},
                                                     {"repository", "a/b"},
                                                     {"cwd", "/w"}})
                                << job;
        QTest::newRow("setup") << source("setup", {{"commands", "npm ci"}, {"cwd", "/w"}}) << job;
        QTest::newRow("tool") << QJsonObject{{"kind", "tool"},
                                             {"tool", "Bash"},
                                             {"input", QJsonObject{{"command", "ls"},
                                                                   {"description", "List"},
                                                                   {"items", QJsonArray{"a"}}}}}
                              << QStringList{"command", "command_complete", "reason",
                                             "request_type"};
    }
    void noTextOfAJobOrToolCallGoesOutUnredacted() {
        QFETCH(QJsonObject, source);
        QFETCH(QStringList, fields);
        const auto kind = source.value("kind").toString();
        const auto ask = [&kind](const QJsonObject& from) {
            if (kind == "tool") {
                const auto tool = from.value("tool").toString();
                return toolCallQuestion(tool, from.value("input").toObject(),
                                        {{"reason", "Claude wants to use " + tool + "."},
                                         {"request_type", "claude_tool"}});
            }
            QJsonObject task{{"task_id", "t-1"}, {"kind", kind}, {"title", from.value("title")}};
            const auto execution = from.value("execution").toObject();
            if (kind != "setup")
                return managedTaskQuestion(task, execution, false);
            task.insert("kind", "process");
            task.insert("execution",
                        QJsonObject{{"worktree_setup",
                                     QJsonObject{{"commands", execution.value("commands")}}}});
            return managedTaskQuestion(
                task, {{"shell_command", "sh setup"}, {"cwd", execution.value("cwd")}}, true);
        };
        QCOMPARE(ask(source).outgoing.keys(), fields);
        const QString secret = "made-up-" + QString::number(918273645);
        for (const auto& text : textsWithSecret(secret)) {
            for (const auto& [where, changed] : withEachText(source, text)) {
                if (where == "kind")
                    continue;
                const auto question = ask(changed.toObject());
                const auto outgoing = json(question.outgoing);
                QVERIFY2(json(question.local).contains(secret.toUtf8()), qPrintable(where));
                QVERIFY2(!outgoing.contains(secret.toUtf8()),
                         qPrintable(where + ": " + QString::fromUtf8(outgoing)));
                QCOMPARE(question.outgoing.keys(), fields);
                // Every copy names the variables; that their values are not here goes without
                // saying.
                if (!where.contains("env_delta"))
                    QVERIFY2(!question.outgoing.value("command_complete").toBool(),
                             qPrintable(where));
            }
        }
    }

    void aSetupShowsItsCommandsUnlessTheirRecordWasCut() {
        const auto ask = [](const QString& commands) {
            return managedTaskQuestion(
                {{"task_id", "t"},
                 {"kind", "process"},
                 {"title", "Setup"},
                 {"execution",
                  QJsonObject{{"worktree_setup", QJsonObject{{"commands", commands}}}}}},
                shellExecution("set -e\nnpm ci"), true);
        };
        QCOMPARE(ask("npm ci").local.value("command").toString(), "npm ci");
        QVERIFY(ask("npm ci").local.value("reason").toString().contains("worktree changed"));
        QVERIFY(ask("npm ci").outgoing.value("command_complete").toBool());
        QCOMPARE(ask(QString(maximumRecordedSetupCommands, 'x')).local.value("command").toString(),
                 "set -e\nnpm ci");
    }

    // The script around the commands holds configuration and paths, which stay on this machine.
    void aSetupNeverSendsItsScript_data() {
        QTest::addColumn<int>("recorded");
        QTest::addColumn<bool>("complete");
        QTest::newRow("whole") << int(maximumRecordedSetupCommands) - 1 << true;
        QTest::newRow("may be cut") << int(maximumRecordedSetupCommands) << false;
    }
    void aSetupNeverSendsItsScript() {
        QFETCH(int, recorded);
        QFETCH(bool, complete);
        const QString commands(recorded, 'x');
        const QString script = "SETUP_STATE='/Users/someone/state'\n" + commands + "\nlast-step";
        const auto question = managedTaskQuestion(
            {{"task_id", "t"},
             {"kind", "process"},
             {"title", "Setup"},
             {"execution", QJsonObject{{"worktree_setup", QJsonObject{{"commands", commands}}}}}},
            shellExecution(script), true);
        QCOMPARE(question.local.value("command").toString(), complete ? commands : script);
        QVERIFY(question.local.value("command_complete").toBool());
        QCOMPARE(question.outgoing.value("command").toString(), commands);
        QCOMPARE(question.outgoing.value("command_complete").toBool(!complete), complete);
        QVERIFY(!json(question.outgoing).contains("/Users/someone"));
        const auto reason = question.outgoing.value("reason").toString();
        QCOMPARE(reason.contains("may be longer than what is shown here"), !complete);
        QCOMPARE(reason.contains("Read all of it in FaifoCode"), !complete);
    }

    void anAgentJobShowsItsPromptOnlyLocally() {
        const auto question = managedTaskQuestion(
            {{"task_id", "t"}, {"kind", "agent"}, {"title", "Review"}},
            {{"prompt", "Read the diff\nthen report"}, {"provider", "codex"}, {"cwd", "/w"}},
            false);
        QCOMPARE(question.local.value("command").toString(), "Read the diff\nthen report");
        QVERIFY(!json(question.outgoing).contains("Read the diff"));
        QVERIFY(question.outgoing.value("reason").toString().contains("not shown here"));
    }

    void aToolCallSaysWhenItsInputIsCut() {
        const auto question = toolCallQuestion(
            "Bash", {{"command", QString(6000, 'y')}, {"description", "Build"}}, {});
        QVERIFY(question.local.value("command_complete").toBool());
        QVERIFY(question.local.value("command").toString().contains("\"description\": \"Build\""));
        QCOMPARE(question.outgoing.value("command").toString().size(), outgoingCommandCharacters);
        QVERIFY(question.outgoing.value("reason").toString().contains("more characters"));
        // The provider already waits, so even a huge input is asked about, and says it was cut.
        const auto huge = toolCallQuestion("Write", {{"content", QString(400000, 'z')}}, {});
        QVERIFY(json(huge.local).size() <= maximumApprovalQuestionBytes);
        QVERIFY(!huge.local.value("command_complete").toBool(true));
        QVERIFY(huge.local.value("reason").toString().contains("too long to show in full"));
    }

    void aCommandThatCannotBeShownInFullDoesNotFit() {
        QVERIFY(fitsApprovalQuestion("T", shellExecution(QString(90000, 'x'))));
        // Each of these characters is written as a code.
        QVERIFY(!fitsApprovalQuestion("T", shellExecution(QString(90000, QChar(0x200B)))));
        const auto question = processQuestion(shellExecution(QString(90000, QChar(0x200B))));
        QVERIFY(json(question.local).size() <= maximumApprovalQuestionBytes);
        QVERIFY(!question.local.value("command_complete").toBool(true));
    }

    // What fits before the job has an id is still whole in the question asked with one.
    void theLargestCommandThatFitsIsShownInFull() {
        const auto ask = [](const qsizetype length) {
            return managedTaskQuestion(
                {{"task_id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
                 {"kind", "process"},
                 {"title", "T"}},
                shellExecution(QString(length, 'x')), false);
        };
        const auto largest = maximumApprovalQuestionBytes - (json(ask(1).local).size() - 1);
        QVERIFY(fitsApprovalQuestion("T", shellExecution(QString(largest, 'x'))));
        const auto question = ask(largest);
        QCOMPARE(json(question.local).size(), maximumApprovalQuestionBytes);
        QCOMPARE(question.local.value("command").toString().size(), largest);
        QVERIFY(question.local.value("command_complete").toBool());
        QVERIFY(!fitsApprovalQuestion("T", shellExecution(QString(largest + 1, 'x'))));
        QVERIFY(!ask(largest + 1).local.value("command_complete").toBool(true));
    }

    // Keeping the layout must not keep anything the plain redaction takes out.
    void redactionKeepsTheLayoutAndNothingElse_data() {
        QTest::addColumn<QString>("source");
        QTest::addColumn<bool>("hidden");
        QTest::addColumn<QString>("shown"); // when the lines let more be found
        const auto row = [](const char* name, const QString& source, const bool hidden,
                            const QString& shown = {}) {
            QTest::newRow(name) << source << hidden << shown;
        };
        row("plain", "make\n\tall", false);
        row("assignment", "token=s3cr3t next", true);
        row("assignment over lines", "token=\ns3cr3t\nnext", true);
        row("inside the secret", "password=s3c\nr3t end", true);
        row("inside the key", "pass\nword=s3cr3t", true);
        row("option", "x --api-key\ns3cr3t y", true, "x --api-key\n[redacted] y");
        row("option and space", "x --secret \ns3cr3t y", true);
        row("bearer", "Bearer abc\ndef.ghi", true);
        row("basic", "a\nBasic  Zm9v\r\nb", true, "a\nBasic  [redacted]\r\nb");
        row("start of a line", "ls\nPASSWORD=s3cr3t\nmake", true, "ls\nPASSWORD=[redacted]\nmake");
        row("url", "curl https://user:pw@example.test/a?token=s3cr3t\nls", true);
        row("url over lines", "curl https://example.test/\na?key=s3cr3t#f", true);
        row("whole url", "https://user:pw@example.test/a?b=c", true);
        row("two on one line", "token=one password=two\ncookie=three", true);
        row("nested", "authorization=https://a.test/?token=x\n1", true);
        row("trailing controls", "ls\n\n", false);
        row("only controls", "\n\r\n", false);
        row("empty", "", false);
    }
    void redactionKeepsTheLayoutAndNothingElse() {
        QFETCH(QString, source);
        QFETCH(bool, hidden);
        QFETCH(QString, shown);
        const auto redacted = redactCloudText(source);
        if (shown.isEmpty())
            QCOMPARE(withoutControls(redacted.text), sanitizeCloudText(source));
        else
            QCOMPARE(redacted.text, shown);
        QCOMPARE(redacted.hidden, hidden);
        QVERIFY2(!withoutControls(redacted.text).contains("s3cr3t"), qPrintable(redacted.text));
        if (!hidden)
            QCOMPARE(redacted.text, source);
    }

    // Through the daemon: who gets which copy, and what reaches the disk.
    void onlyLocalClientsGetTheExactCopy() {
        REQUIRE_LOCAL_JOBS();
        QTemporaryDir directory;
        const auto cwd = QFileInfo(directory.path()).canonicalFilePath();
        QVERIFY(writeFakeCodex(directory.filePath(fixtureName("fake-codex")),
                               directory.filePath("provider.log")));
        const auto databasePath = directory.filePath("journal.sqlite");
        LocalJournal journal(databasePath);
        StoredSession owner;
        owner.id = "owner";
        owner.worktreePath = cwd;
        owner.adapter = "codex";
        owner.state = "ready";
        owner.executionPolicy = "ask";
        QVERIFY(journal.upsertSession(owner));
        CodexAdapter adapter(directory.filePath(fixtureName("fake-codex")));
        SessionHost host(&journal, &adapter);
        const auto cleanup = qScopeGuard([&] { adapter.stop(); });
        LocalIpcServer server(&host, directory.filePath("ipc.sock"), "user-token");
        QVERIFY2(server.listen(), qPrintable(server.errorString()));
        Client user(server);
        QVERIFY(user.call(request("daemon.hello", {{"token", "user-token"}, {"client_id", "test"}}))
                    .value("ok")
                    .toBool());
        Client agent(server);
        QVERIFY(agent.call(request("daemon.hello", {{"agent_token", host.agentToken("owner")}}))
                    .value("ok")
                    .toBool());

        const QString secret = "exact-copy-only-91827364";
#ifdef Q_OS_WIN
        // cmd.exe takes one line, so the daemon refuses more. The value ends at the space.
        const QString command = "echo token=" + secret + " && echo done";
        const QString redactedCommand = "echo token=[redacted] && echo done";
#else
        // A value may go on in the next line, so what touches it is hidden as well.
        const QString command = "echo token=" + secret + "\necho done";
        const QString redactedCommand = "echo token=[redacted] done";
#endif
        const QJsonObject spec{
            {"client_request_id", "ask"},
            {"kind", "process"},
            {"title", "Ask first"},
            {"timeout_ms", 10000},
            {"execution_spec", QJsonObject{{"explicit_shell_command", command},
                                           {"cwd", cwd},
                                           {"env_delta", QJsonObject{{"KEY", secret + "-env"}}}}}};
        const auto started = user.call(request("session.task.start", spec, "owner"));
        QVERIFY2(started.value("ok").toBool(), json(started).constData());

        // The live event on the local socket.
        QTRY_COMPARE(user.approvals().size(), 1);
        const auto event = user.approvals().first();
        QCOMPARE(event.value("command").toString(), command);
        QCOMPARE(event.value("environment").toArray().first().toObject().value("value").toString(),
                 secret + "-env");
        QVERIFY(!event.value("approval_id").toString().isEmpty());
        QCOMPARE(event.value("kind").toString(), "approval");

        // A window that opens later asks for what is pending.
        const auto local = user.call(request("session.pending_approvals", {}, "owner"));
        const auto pending = local.value("pending_approvals").toArray().first().toObject();
        QCOMPARE(pending.value("command").toString(), command);
        QCOMPARE(pending.value("approval_id"), event.value("approval_id"));

        // The relay's requests get the redacted copy.
        const auto relayed = host.handleCommand(request("session.pending_approvals", {}, "owner"),
                                                "cloud-control-v2");
        const auto remote = relayed.value("pending_approvals").toArray().first().toObject();
        QCOMPARE(remote.value("command").toString(), redactedCommand);
        QVERIFY(!remote.value("command_complete").toBool(true));
        QVERIFY(!json(relayed).contains(secret.toUtf8()));
        for (const auto* type : {"session.transcript_window", "session.events_after"}) {
            const auto reply =
                host.handleCommand(request(type, {{"cursor", 0}}, "owner"), "cloud-control-v2");
            QVERIFY2(!json(reply).contains(secret.toUtf8()), type);
        }

        // An agent's connection neither asks for it nor is told.
        const auto refused = agent.call(request("session.pending_approvals", {}, "owner"));
        QCOMPARE(refused.value("error_code").toString(), "forbidden");
        for (const auto* type : {"session.task.list", "session.task.get"}) {
            const auto reply = agent.call(request(
                type, {{"task_id", started.value("task").toObject().value("task_id")}}, "owner"));
            QVERIFY2(!json(reply).contains(secret.toUtf8()), type);
        }
        QVERIFY(agent.approvals().isEmpty());

        // The journal and every file beside it.
        const auto events = journal.eventsAfter("owner", 1, 0);
        QVERIFY(QJsonDocument(events).toJson().contains("approval.requested"));
        const auto exactNowhere = [&] {
            const QDir folder(directory.path());
            for (const auto& entry : folder.entryInfoList({"journal.sqlite*"}, QDir::Files)) {
                QFile file(entry.filePath());
                if (!file.open(QIODevice::ReadOnly) || file.readAll().contains(secret.toUtf8()))
                    return false;
            }
            return true;
        };
        QVERIFY(exactNowhere());
        QVERIFY(user.call(request("approval.resolve",
                                  {{"approval_id", event.value("approval_id")},
                                   {"resolution", QJsonObject{{"decision", "decline"}}}},
                                  "owner"))
                    .value("ok")
                    .toBool());
        QVERIFY(user.call(request("session.pending_approvals", {}, "owner"))
                    .value("pending_approvals")
                    .toArray()
                    .isEmpty());
        QVERIFY(exactNowhere());

        // What cannot be shown in full is refused, not asked about.
        auto unreadable = spec;
        unreadable.insert("client_request_id", "unreadable");
        unreadable.insert(
            "execution_spec",
            QJsonObject{{"explicit_shell_command", QString(20000, QChar(0x200B))},
                        {"cwd", cwd},
                        {"env_delta", QJsonObject{{"PAD", QString(10000, QChar(0x200B))}}}});
        const auto denied = user.call(request("session.task.start", unreadable, "owner"));
        QCOMPARE(denied.value("error_code").toString(), "command_too_long_to_review");
        QCOMPARE(user.approvals().size(), 1);
    }
};

} // namespace faifocode::daemon

QTEST_GUILESS_MAIN(faifocode::daemon::ApprovalQuestionTest)
#include "ApprovalQuestionTest.moc"
