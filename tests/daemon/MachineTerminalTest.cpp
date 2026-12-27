#include "ipc/LocalIpcServer.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "terminal/TerminalHost.h"

#include <QDirIterator>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtEndian>
#include <QtTest>

#include <algorithm>
#include <csignal>
#include <memory>
#include <sys/stat.h>

using namespace faifocode::daemon;
using terminal::TerminalHost;
using terminal::TerminalLimits;

namespace {

const QByteArray localToken("local-test-token-with-at-least-32-bytes");

QStringList messages;
void collectMessage(QtMsgType, const QMessageLogContext&, const QString& text) {
    messages.append(text);
}

QJsonObject envelope(const QString& type, const QJsonObject& payload) {
    return {{"protocol_version", protocol::currentVersion},
            {"message_id", QUuid::createUuid().toString()},
            {"message_type", type},
            {"sent_at", protocol::timestamp()},
            {"payload", payload}};
}

bool alive(const qint64 pid) {
    QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!stat.open(QIODevice::ReadOnly))
        return false;
    const QByteArray line = stat.readAll();
    return line.mid(line.lastIndexOf(')') + 2, 1) != "Z";
}

// One connection to the daemon's socket, with what a desktop keeps of one terminal.
class Client final : public QObject {
  public:
    explicit Client(const QString& endpoint, const QJsonObject& credential = {}) {
        connect(&socket_, &QLocalSocket::readyRead, this, [this] {
            if (!pace_.isActive())
                read(socket_.readAll());
        });
        socket_.connectToServer(endpoint);
        if (!socket_.waitForConnected(2'000))
            return;
        auto hello = credential;
        if (hello.isEmpty())
            hello.insert("token", QString::fromLatin1(localToken));
        hello.insert("protocol_minor", protocol::currentMinor);
        hello_ = call("daemon.hello", hello);
    }

    // Returns the identifier its reply has in replies().
    QString send(const QString& type, const QJsonObject& payload) {
        const auto request = envelope(type, payload);
        socket_.write(protocol::encodeFrame(request));
        return request.value("message_id").toString();
    }

    QJsonObject call(const QString& type, const QJsonObject& payload = {}, int timeoutMs = 10'000) {
        const auto request = envelope(type, payload);
        const QString id = request.value("message_id").toString();
        socket_.write(protocol::encodeFrame(request));
        QElapsedTimer timer;
        timer.start();
        while (!replies_.contains(id) && timer.elapsed() < timeoutMs)
            QTest::qWait(2);
        return replies_.take(id);
    }

    QJsonObject open(const QString& path, const QJsonObject& more = {}) {
        QJsonObject payload{{"path", path}, {"rows", 24}, {"columns", 80}};
        for (auto field = more.begin(); field != more.end(); ++field)
            payload.insert(field.key(), field.value());
        return call("pty.open", payload);
    }

    QJsonObject attach(QJsonObject payload) {
        if (!payload.contains("terminal_id"))
            payload.insert("terminal_id", terminal);
        return call("pty.attach", payload);
    }

    QJsonObject type(const QByteArray& input) {
        auto payload = target();
        payload.insert("offset", inputOffset);
        payload.insert("data", QString::fromLatin1(input.toBase64()));
        const auto reply = call("pty.write", payload);
        if (reply.value("ok").toBool())
            inputOffset = reply.value("input_offset").toInteger();
        return reply;
    }

    // From here on, reads as a link of this speed delivers.
    void slowDown(const qint64 bytesPerSecond) {
        socket_.setReadBufferSize(64 * 1024);
        connect(&pace_, &QTimer::timeout, this, [this, bytesPerSecond] {
            read(socket_.read(
                std::max<qint64>(0, paced_.elapsed() * bytesPerSecond / 1'000 - taken_)));
        });
        paced_.start();
        pace_.start(5);
    }

    // For requests sent with send().
    [[nodiscard]] QHash<QString, QJsonObject> replies() const { return replies_; }

    [[nodiscard]] QJsonObject target() const {
        return {{"terminal_id", terminal}, {"attachment_id", attachment}};
    }

    // The value a command printed as @<name>=<value>; The terminal also shows the command itself,
    // with %s there, before it has run.
    [[nodiscard]] QByteArray printed(const QByteArray& name) const {
        const qsizetype from = output.lastIndexOf('@' + name + '=');
        const qsizetype end = output.indexOf(';', from);
        if (from < 0 || end < 0)
            return {};
        const QByteArray value = output.mid(from + name.size() + 2, end - from - name.size() - 2);
        return value.startsWith('%') ? QByteArray{} : value;
    }

    QLocalSocket socket_;
    QJsonObject hello_;
    QString terminal;
    QString attachment;
    qint64 inputOffset{0};
    qint64 offset{0}; // Next expected output byte.
    QByteArray output;
    bool acknowledges{true};
    bool inOrder{true};
    QList<QJsonObject> resets;
    QList<QJsonObject> outputs;
    QList<QJsonObject> exits;
    QList<QJsonObject> detachments;

  private:
    void attached(const QJsonObject& reply) {
        terminal = reply.value("terminal_id").toString();
        attachment = reply.value("attachment_id").toString();
        inputOffset = reply.value("input_offset").toInteger();
        offset = reply.value("offset").toInteger();
    }

    void read(const QByteArray& bytes) {
        taken_ += bytes.size();
        buffer_ += bytes;
        while (buffer_.size() >= 4) {
            const auto size = qFromBigEndian<quint32>(buffer_.constData());
            if (buffer_.size() < qsizetype(size) + 4)
                return;
            const auto message = QJsonDocument::fromJson(buffer_.mid(4, size)).object();
            buffer_.remove(0, qsizetype(size) + 4);
            const auto payload = message.value("payload").toObject();
            const QString type = message.value("message_type").toString();
            if (message.contains("correlation_id")) {
                // Before the output that may follow in the same read.
                if (payload.contains("attachment_id"))
                    attached(payload);
                replies_.insert(message.value("correlation_id").toString(), payload);
            } else if (type == "pty.output")
                take(payload);
            else if (type == "pty.exited")
                exits.append(payload);
            else if (type == "pty.detached")
                detachments.append(payload);
        }
    }

    void take(const QJsonObject& event) {
        outputs.append(event);
        const auto bytes = QByteArray::fromBase64(event.value("data").toString().toLatin1());
        const qint64 from = event.value("offset").toInteger();
        if (event.value("reset").toBool()) {
            resets.append(event);
            output.clear();
            offset = from;
        }
        inOrder = inOrder && from == offset;
        offset = from + bytes.size();
        output += bytes;
        if (acknowledges)
            send("pty.ack", {{"terminal_id", event.value("terminal_id")},
                             {"attachment_id", event.value("attachment_id")},
                             {"offset", offset}});
    }

    QByteArray buffer_;
    QHash<QString, QJsonObject> replies_;
    QTimer pace_;
    QElapsedTimer paced_;
    qint64 taken_{0};
};

struct Daemon final {
    explicit Daemon(TerminalLimits limits = {}) {
        root = QFileInfo(directory.path()).canonicalFilePath() + "/repo";
        roots = {root};
        QDir().mkpath(root + "/sub");
        journal = std::make_unique<LocalJournal>(directory.filePath("journal.sqlite3"));
        StoredSession conversation; // For a connection of an agent.
        conversation.id = "conversation";
        conversation.worktreePath = root;
        conversation.adapter = "codex";
        conversation.state = "ready";
        journal->upsertSession(conversation);
        host = std::make_unique<SessionHost>(journal.get(), &adapter);
        terminals = std::make_unique<TerminalHost>([this] { return roots; }, limits, nullptr);
        server = std::make_unique<LocalIpcServer>(host.get(), directory.filePath("daemon.sock"),
                                                  localToken);
        server->setTerminals(terminals.get());
        listening = server->listen();
    }
    [[nodiscard]] QString endpoint() const { return server->serverName(); }

    QTemporaryDir directory;
    QString root;
    QStringList roots; // The registered checkouts.
    CodexAdapter adapter{QStringLiteral("/nonexistent/faifocode-codex")};
    std::unique_ptr<LocalJournal> journal;
    std::unique_ptr<SessionHost> host;
    std::unique_ptr<TerminalHost> terminals;
    std::unique_ptr<LocalIpcServer> server;
    bool listening{false};
};

QString code(const QJsonObject& reply) { return reply.value("error_code").toString(); }

} // namespace

// The terminals of a Linux machine window, over the daemon's real socket and with real shells
// (docs/decisions/2026-12-22-linux-machine-terminal.md). Commands print @name=value; with the
// value computed, so that the echo of the command line never matches.
class MachineTerminalTest final : public QObject {
    Q_OBJECT

    static constexpr int wait = 15'000;

  private slots:
    void initTestCase() { ::signal(SIGPIPE, SIG_IGN); }

    void onlyTheOwnersSocketHasTerminals() {
        Daemon daemon;
        QVERIFY(daemon.listening);
        Client owner(daemon.endpoint());
        QVERIFY(owner.hello_.value("features").toArray().contains("pty/1"));
        QVERIFY(owner.hello_.value("features").toArray().contains("pty.close_checked/1"));
        const QJsonObject payload{{"path", daemon.root}, {"rows", 24}, {"columns", 80}};
        for (const char* type : {"pty.open", "pty.list", "pty.attach", "pty.write", "pty.close"}) {
            const auto request = envelope(QLatin1String(type), payload);
            QCOMPARE(code(daemon.host->handleCommand(request, "cloud-control-v2")),
                     QString("forbidden"));
            QJsonObject deferred;
            daemon.host->handleCommandDeferred(
                request, "cloud-control-v2",
                [&deferred](const QJsonObject& reply) { deferred = reply; });
            QCOMPARE(code(deferred), QString("forbidden"));
        }
        Client agent(daemon.endpoint(),
                     {{"agent_token", daemon.host->agentToken(QStringLiteral("conversation"))}});
        QVERIFY(agent.hello_.value("agent").toBool());
        QVERIFY(!agent.hello_.contains("features"));
        QCOMPARE(code(agent.call("pty.open", payload)), QString("forbidden"));
        QCOMPARE(code(agent.call("pty.list")), QString("forbidden"));
        QCOMPARE(daemon.terminals->openCount(), 0);

        // Without terminals, as on macOS, nothing is advertised and nothing starts.
        LocalIpcServer plain(daemon.host.get(), daemon.directory.filePath("plain.sock"),
                             localToken);
        QVERIFY(plain.listen());
        Client other(plain.serverName());
        QVERIFY(!other.hello_.value("features").toArray().contains("pty/1"));
        QVERIFY(!other.hello_.value("features").toArray().contains("pty.close_checked/1"));
        QCOMPARE(code(other.call("pty.open", payload)), QString("unsupported"));
    }

    void startsInARegisteredFolderWithTheGrid() {
        Daemon daemon;
        Client client(daemon.endpoint());
        const auto refused = [&](const QString& path, int rows = 24, int columns = 80) {
            return code(
                client.call("pty.open", {{"path", path}, {"rows", rows}, {"columns", columns}}));
        };
        QCOMPARE(refused("/"), QString("outside_workspace"));
        QCOMPARE(refused(daemon.root + "/../"), QString("outside_workspace"));
        QCOMPARE(refused("repo"), QString("invalid_path"));
        QCOMPARE(refused(daemon.root + "/missing"), QString("not_found"));
        QCOMPARE(refused(daemon.root, 1), QString("invalid_grid"));
        QCOMPARE(refused(daemon.root, 24, 2'001), QString("invalid_grid"));

        const auto opened = client.open(daemon.root + "/sub");
        QVERIFY2(opened.value("ok").toBool(), QJsonDocument(opened).toJson());
        QCOMPARE(opened.value("shell_integration").toString(), QString("none"));
        QVERIFY(opened.value("no_new_privileges").isBool());
        client.type("printf '@where=%s;' \"$(pwd)\"; printf '@grid=%s;' \"$(stty size)\"\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("grid"), QByteArray("24 80"), wait);
        QCOMPARE(client.printed("where"), QFile::encodeName(daemon.root + "/sub"));

        auto resize = client.target();
        resize.insert("rows", 40);
        resize.insert("columns", 132);
        QVERIFY(client.call("pty.resize", resize).value("ok").toBool());
        client.type("printf '@grid=%s;' \"$(stty size)\"\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("grid"), QByteArray("40 132"), wait);
        QCOMPARE(client.outputs.last().value("rows").toInt(), 40);

        const auto listed = client.call("pty.list").value("terminals").toArray();
        QCOMPARE(listed.size(), 1);
        QCOMPARE(listed.first().toObject().value("path").toString(), daemon.root + "/sub");
        QVERIFY(listed.first().toObject().value("attached").toBool());
        QVERIFY(client.inOrder);
    }

    // The scripts are files of the daemon, loaded without a change to the user's own.
    void aShellMarksItsPromptsWhenAsked() {
        Daemon daemon;
        Client client(daemon.endpoint());
        const auto opened = client.open(daemon.root + "/sub", {{"shell_integration", true}});
        QVERIFY2(opened.value("ok").toBool(), QJsonDocument(opened).toJson());
        const QString shell = QFileInfo(opened.value("shell").toString()).fileName();
        const bool known = QStringList{"bash", "fish", "zsh"}.contains(shell);
        QCOMPARE(opened.value("shell_integration").toString(), known ? shell : QString("none"));
        if (!known)
            QSKIP("There is no script for this account's shell.");
        const QByteArray directory =
            "\x1b]7;file://" + QFile::encodeName(daemon.root + "/sub") + '\a';
        QTRY_VERIFY_WITH_TIMEOUT(client.output.contains(directory), wait);
        client.type("(exit 7)\n");
        QTRY_VERIFY_WITH_TIMEOUT(client.output.contains("\x1b]133;D;7"), wait);
        QVERIFY(client.output.contains("\x1b]133;C"));
        // Nothing of it is left in what the shell passes on.
        client.type("printf '@left=%s;' \"$(env | grep -c FAIFOCODE_)\"\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("left"), QByteArray("0"), wait);
    }

    // A link in the checkout's place may lead anywhere. A checkout that moved and left the link
    // itself looks the same, and opens again once it is added where it is now.
    void aCheckoutReplacedByALinkOpensNoTerminal() {
        Daemon daemon;
        Client client(daemon.endpoint());
        const QString moved = daemon.directory.filePath("moved");
        QVERIFY(QDir().rename(daemon.root, moved));
        QVERIFY(QFile::link(moved, daemon.root));
        for (const auto& path : {daemon.root, daemon.root + "/sub", moved}) {
            const auto reply =
                client.call("pty.open", {{"path", path}, {"rows", 24}, {"columns", 80}});
            QCOMPARE(code(reply), QString("outside_workspace"));
        }
        QCOMPARE(daemon.terminals->openCount(), 0);

        daemon.roots.append(QFileInfo(moved).canonicalFilePath());
        const auto opened = client.open(moved);
        QVERIFY2(opened.value("ok").toBool(), QJsonDocument(opened).toJson());
    }

    void theShellGetsNothingOfTheDaemons() {
        qputenv("ANTHROPIC_API_KEY", "provider-key-value");
        qputenv("OPENAI_API_KEY", "provider-key-value");
        qputenv("FAIFOCODE_CONTROL_URL", "https://daemon-setting.invalid");
        qputenv("LD_LIBRARY_PATH", "/daemon/libraries");
        qputenv("QT_PLUGIN_PATH", "/daemon/plugins");
        qputenv("FAIFO_TEST_TOKEN", localToken);
        const mode_t previousMask = ::umask(077);
        Daemon daemon;
        messages.clear();
        const auto previousHandler = qInstallMessageHandler(collectMessage);
        Client client(daemon.endpoint());
        const auto opened = client.open(daemon.root);
        // The environment the shell was started with, before any profile ran.
        client.type(
            "echo; for v in $(tr '\\0 ' '\\n_' < /proc/$$/environ); do printf 'E:%s\\n' \"$v\"; "
            "done; ls -l /proc/$$/fd > fds; printf '@mask=%s;' \"$(umask)\"; "
            "grep Sig[BI] /proc/$$/status; printf '@typed=%s;' $((40+2))marker\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("typed"), QByteArray("42marker"), wait);
        const QByteArray input = "secret-input-7f3a";
        client.type("printf '@reads=%s;' $((1)); cat > /dev/null\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("reads"), QByteArray("1"), wait);
        QTest::qWait(200); // For cat to start: the shell would take ^D as text.
        client.type(input + "\n\x04");
        client.type("printf '@done=%s;' $((1+1))\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("done"), QByteArray("2"), wait);
        const auto closed = client.call("pty.close", client.target());
        qInstallMessageHandler(previousHandler);
        ::umask(previousMask);
        for (const char* name : {"ANTHROPIC_API_KEY", "OPENAI_API_KEY", "FAIFOCODE_CONTROL_URL",
                                 "LD_LIBRARY_PATH", "QT_PLUGIN_PATH", "FAIFO_TEST_TOKEN"})
            qunsetenv(name);
        QVERIFY2(opened.value("ok").toBool(), QJsonDocument(opened).toJson());
        QVERIFY(closed.value("ok").toBool());

        QSet<QByteArray> names;
        for (const QByteArray& line : client.output.split('\n'))
            if (line.startsWith("E:"))
                names.insert(line.mid(2).split('=').first().trimmed());
        for (const char* name : {"HOME", "USER", "SHELL", "PATH", "TERM", "TERM_PROGRAM"})
            QVERIFY2(names.contains(name), name);
        static const QSet<QByteArray> allowed{
            "HOME",     "USER", "LOGNAME",         "SHELL",
            "PATH",     "TERM", "COLORTERM",       "TERM_PROGRAM",
            "LANGUAGE", "LANG", "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS"};
        for (const QByteArray& name : std::as_const(names))
            QVERIFY2(allowed.contains(name) || name.startsWith("LC_"), name);
        QVERIFY(!client.output.contains(localToken));
        QVERIFY(!client.output.contains("provider-key-value"));
        QVERIFY(!client.output.contains("daemon-setting"));
        QCOMPARE(client.printed("mask").toInt(nullptr, 8), 022);

        // Neither the log nor anything the daemon wrote has the input or the output.
        const QString log = messages.join('\n');
        QVERIFY2(log.contains("opened") && log.contains("ended"), qPrintable(log));
        QVERIFY(!log.contains(QString::fromLatin1(input)));
        QVERIFY(!log.contains("42marker"));
        daemon.server.reset();
        daemon.host.reset();
        daemon.journal.reset();
        QDirIterator files(daemon.directory.path(), QDir::Files | QDir::Hidden,
                           QDirIterator::Subdirectories);
        int checked = 0;
        while (files.hasNext()) {
            QFile file(files.next());
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QByteArray bytes = file.readAll();
            QVERIFY2(!bytes.contains(input) && !bytes.contains("42marker"),
                     qPrintable(file.fileName()));
            ++checked;
        }
        QVERIFY(checked >= 2);
        // No descriptor of the daemon's: not its journal, its sockets or a terminal's other end.
        QFile descriptors(daemon.root + "/fds");
        QVERIFY(descriptors.open(QIODevice::ReadOnly));
        const QByteArray open = descriptors.readAll();
        QVERIFY2(open.contains("/dev/pts/"), open);
        for (const char* foreign : {"journal", "socket:", "ptmx", "daemon.sock"})
            QVERIFY2(!open.contains(foreign), open);
    }

    void inputIsTakenInOrderAndOnlyFromTheAttachedClient() {
        TerminalLimits limits;
        limits.pendingInputBytes = 64 * 1024;
        Daemon daemon(limits);
        Client client(daemon.endpoint());
        client.open(daemon.root);
        QVERIFY(client.type("printf '@one=%s;' $((1))\n").value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("one"), QByteArray("1"), wait);

        const qint64 expected = client.inputOffset;
        for (const qint64 wrong : {expected + 5, expected - 1, qint64(0)}) {
            client.inputOffset = wrong;
            const auto gap = client.type("printf '@wrong=%s;' $((1))\n");
            QCOMPARE(code(gap), QString("input_gap"));
            QCOMPARE(gap.value("input_offset").toInteger(), expected);
        }
        client.inputOffset = expected;
        auto broken = client.target();
        broken.insert("offset", expected);
        broken.insert("data", "not base64!");
        QCOMPARE(code(client.call("pty.write", broken)), QString("invalid_request"));
        QCOMPARE(code(client.type(QByteArray(64 * 1024 + 1, 'x'))), QString("input_too_large"));

        Client other(daemon.endpoint());
        auto stolen = client.target();
        stolen.insert("offset", expected);
        stolen.insert("data", QString::fromLatin1(QByteArray("x\n").toBase64()));
        QCOMPARE(code(other.call("pty.write", stolen)), QString("not_attached"));
        QCOMPARE(code(other.call("pty.resize", stolen)), QString("not_attached"));

        // A program that reads nothing: the daemon keeps a bounded amount for it.
        client.type("stty raw -echo; printf '@raw=%s;' $((1)); sleep 30\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("raw"), QByteArray("1"), wait);
        QString last;
        for (int piece = 0; piece < 40 && last.isEmpty(); ++piece)
            last = code(client.type(QByteArray(16 * 1024, 'x')));
        QCOMPARE(last, QString("input_full"));
        QVERIFY(!client.output.contains("wrong=1"));
    }

    void aLostConnectionMissesNothing() {
        Daemon daemon;
        auto client = std::make_unique<Client>(daemon.endpoint());
        client->open(daemon.root);
        client->type("stty -echo; PS1=; printf '@ready=%s;' $((1))\n");
        QTRY_COMPARE_WITH_TIMEOUT(client->printed("ready"), QByteArray("1"), wait);
        client->type("i=0; while [ $i -lt 4000 ]; do i=$((i+1)); echo \"line $i of it\"; "
                     "[ $((i % 100)) = 0 ] && sleep 0.02; done; printf '@end=%s;' $((2+2))\n");
        QTRY_VERIFY_WITH_TIMEOUT(client->output.contains("line 500 of it"), wait);
        const QString terminal = client->terminal;
        const QString attachment = client->attachment;
        const qint64 offset = client->offset;
        const QByteArray before = client->output;
        client->socket_.abort();
        QTest::qWait(300);

        Client again(daemon.endpoint());
        const auto listed = again.call("pty.list").value("terminals").toArray();
        QCOMPARE(listed.size(), 1);
        QVERIFY(!listed.first().toObject().value("attached").toBool());
        const auto reply = again.attach({{"terminal_id", terminal},
                                         {"previous_attachment_id", attachment},
                                         {"offset", offset}});
        QVERIFY(reply.value("ok").toBool());
        QVERIFY(!reply.value("reset").toBool(true));
        QCOMPARE(reply.value("offset").toInteger(), offset);
        QVERIFY(reply.value("live_offset").toInteger() > offset);
        QTRY_COMPARE_WITH_TIMEOUT(again.printed("end"), QByteArray("4"), wait);
        QVERIFY(again.inOrder);
        QVERIFY(again.resets.isEmpty());
        const QByteArray all = before + again.output;
        qsizetype at = 0;
        for (int line = 1; line <= 4'000; ++line) {
            const QByteArray text = "line " + QByteArray::number(line) + " of it\r\n";
            const qsizetype found = all.indexOf(text, at);
            QVERIFY2(found >= 0 && (line == 1 || found == at), text);
            at = found + text.size();
        }
        // It types on, from the offset the daemon named.
        again.type("printf '@after=%s;' $((3+3))\n");
        QTRY_COMPARE_WITH_TIMEOUT(again.printed("after"), QByteArray("6"), wait);
    }

    void aPasteCutShortCanBeEnded() {
        Daemon daemon;
        auto client = std::make_unique<Client>(daemon.endpoint());
        QVERIFY(!client->open(daemon.root).value("paste_open").toBool(true));
        client->type("exec bash --norc -i\n");
        client->type("bind 'set enable-bracketed-paste on'; PS1='> '; printf '@on=%s;' $((1))\n");
        QTRY_COMPARE_WITH_TIMEOUT(client->printed("on"), QByteArray("1"), wait);
        QTRY_VERIFY_WITH_TIMEOUT(client->output.endsWith("> "), wait);
        // The start arrives in two pieces, and the connection is lost before the end.
        client->type("\x1b[20");
        client->type("0~printf '@pasted=%s;' $((4+4))\n");
        const QJsonObject returning{{"terminal_id", client->terminal},
                                    {"previous_attachment_id", client->attachment}};
        client.reset();

        Client again(daemon.endpoint());
        QVERIFY(again.attach(returning).value("paste_open").toBool());
        again.type("\n");
        QTest::qWait(300);
        QVERIFY(again.printed("pasted").isEmpty());
        again.type("\x1b[201~");
        again.type("\n");
        QTRY_COMPARE_WITH_TIMEOUT(again.printed("pasted"), QByteArray("8"), wait);
        const auto closed = again.attach({{"previous_attachment_id", again.attachment}});
        QVERIFY(!closed.value("paste_open").toBool(true));
    }

    void oneClientAtATime() {
        Daemon daemon;
        Client first(daemon.endpoint());
        Client second(daemon.endpoint());
        first.open(daemon.root);
        const auto refused = second.attach({{"terminal_id", first.terminal}});
        QCOMPARE(code(refused), QString("attached_elsewhere"));
        const auto taken = second.attach({{"terminal_id", first.terminal}, {"take_over", true}});
        QVERIFY(taken.value("ok").toBool());
        QVERIFY(taken.value("reset").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(first.detachments.size(), 1, wait);
        QCOMPARE(first.detachments.first().value("reason").toString(), QString("taken_over"));
        QCOMPARE(code(first.type("printf '@stale=%s;' $((1))\n")), QString("not_attached"));

        // The same client on a new connection, while the old one still looks alive.
        Client back(daemon.endpoint());
        QVERIFY(back.attach({{"terminal_id", second.terminal},
                             {"previous_attachment_id", second.attachment}})
                    .value("ok")
                    .toBool());
        back.type("printf '@mine=%s;' $((1))\n");
        QTRY_COMPARE_WITH_TIMEOUT(back.printed("mine"), QByteArray("1"), wait);
        QVERIFY(!back.output.contains("stale=1"));
        QVERIFY(back.call("pty.detach", back.target()).value("ok").toBool());
        QCOMPARE(code(back.type("x")), QString("not_attached"));
        QCOMPARE(daemon.terminals->openCount(), 1);
        QVERIFY(first.attach({{"terminal_id", second.terminal}}).value("ok").toBool());
    }

    // Its connection was lost before it heard of its attachment.
    void aClientThatMissedTheAnswerIsKnownAgain() {
        Daemon daemon;
        Client first(daemon.endpoint());
        first.open(daemon.root);
        const QString terminal = first.terminal;
        const auto attempt = [&terminal, known = first.attachment](const char* id, int number) {
            return QJsonObject{{"terminal_id", terminal},
                               {"previous_attachment_id", known},
                               {"client_id", id},
                               {"attempt", number}};
        };
        Client unheard(daemon.endpoint());
        QVERIFY(unheard.attach(attempt("one", 2)).value("ok").toBool());
        // An earlier attempt that was held up, or another client, does not replace it.
        QCOMPARE(code(first.attach(attempt("one", 1))), QString("attached_elsewhere"));
        QCOMPARE(code(first.attach(attempt("two", 3))), QString("attached_elsewhere"));
        QCOMPARE(code(first.attach(attempt("", 3))), QString("attached_elsewhere"));
        Client back(daemon.endpoint());
        QVERIFY(back.attach(attempt("one", 3)).value("ok").toBool());
        QVERIFY(unheard.detachments.isEmpty());

        // Another window took over: the first one no longer has a claim.
        Client other(daemon.endpoint());
        QVERIFY(other
                    .attach({{"terminal_id", terminal},
                             {"client_id", "two"},
                             {"attempt", 1},
                             {"take_over", true}})
                    .value("ok")
                    .toBool());
        QCOMPARE(code(back.attach(attempt("one", 4))), QString("attached_elsewhere"));
    }

    void closingEndsNoShellOfAnotherWindow() {
        Daemon daemon;
        Client first(daemon.endpoint());
        first.open(daemon.root);
        const auto mine = first.target();
        Client other(daemon.endpoint());
        QVERIFY(other
                    .attach({{"terminal_id", first.terminal},
                             {"client_id", "two"},
                             {"attempt", 1},
                             {"take_over", true}})
                    .value("ok")
                    .toBool());
        QCOMPARE(code(first.call("pty.close", mine)), QString("attached_elsewhere"));
        // Picked from a list that was made before the other window opened it.
        QCOMPARE(
            code(first.call("pty.close", {{"terminal_id", first.terminal}, {"attachment_id", ""}})),
            QString("attached_elsewhere"));
        QCOMPARE(daemon.terminals->openCount(), 1);
        // The other window did not hear of its attachment, but names itself.
        QVERIFY(first
                    .call("pty.close", {{"terminal_id", first.terminal},
                                        {"attachment_id", ""},
                                        {"client_id", "two"}})
                    .value("ok")
                    .toBool());
        QCOMPARE(daemon.terminals->openCount(), 0);

        // Nobody has it any more.
        first.open(daemon.root);
        const auto left = first.target();
        QVERIFY(first.call("pty.detach", left).value("ok").toBool());
        QVERIFY(other.call("pty.close", left).value("ok").toBool());
        QCOMPARE(daemon.terminals->openCount(), 0);
    }

    void aSlowClientStopsTheProgramButADeadOneDoesNot() {
        TerminalLimits limits;
        limits.historyBytes = 64 * 1024;
        limits.sessionUnacknowledged = 16 * 1024;
        limits.stallMs = 1'000;
        Daemon daemon(limits);
        Client client(daemon.endpoint());
        client.open(daemon.root);
        client.type("stty -echo; printf '@ready=%s;' $((1))\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("ready"), QByteArray("1"), wait);
        QTest::qWait(100);
        client.acknowledges = false;
        const qint64 from = client.offset;
        client.type("i=0; while [ $i -lt 9000 ]; do i=$((i+1)); echo \"row $i of many\"; done; "
                    "touch finished; printf '@end=%s;' $((2+2))\n");
        QTRY_VERIFY_WITH_TIMEOUT(client.offset - from >= limits.sessionUnacknowledged, wait);
        QTest::qWait(400);
        QCOMPARE(client.offset - from, limits.sessionUnacknowledged);
        QVERIFY(!QFile::exists(daemon.root + "/finished"));
        // Input still gets through, so Ctrl-C works.
        QVERIFY(client.call("pty.list").value("ok").toBool());

        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(daemon.root + "/finished"), wait);
        QCOMPARE(client.offset - from, limits.sessionUnacknowledged);
        QTest::qWait(200);
        // It comes back: what it missed is gone, so it starts over at the oldest kept byte.
        client.acknowledges = true;
        auto ack = client.target();
        ack.insert("offset", client.offset);
        QVERIFY(client.call("pty.ack", ack).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("end"), QByteArray("4"), wait);
        QCOMPARE(client.resets.size(), 1);
        QVERIFY(client.inOrder);
        QVERIFY(client.resets.first().value("offset").toInteger() >
                from + limits.sessionUnacknowledged);
        QVERIFY(client.output.contains("row 9000 of many"));
        ack.insert("offset", client.offset + 1);
        QCOMPARE(code(client.call("pty.ack", ack)), QString("invalid_request"));
    }

    void busyTerminalsDoNotKeepAnotherOfTheirConnectionSilent() {
        TerminalLimits limits;
        limits.historyBytes = 64 * 1024;
        limits.sessionUnacknowledged = 16 * 1024;
        limits.connectionUnacknowledged = 32 * 1024;
        limits.stallMs = 1'000;
        Daemon daemon(limits);
        Client client(daemon.endpoint());
        const auto received = [&client](const QString& terminal) {
            return std::count_if(client.outputs.begin(), client.outputs.end(),
                                 [&terminal](const QJsonObject& event) {
                                     return event.value("terminal_id") == terminal;
                                 });
        };
        client.open(daemon.root);
        client.type("stty -echo; PS1=; printf '@ready=%s;' $((1))\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("ready"), QByteArray("1"), wait);
        const QString third = client.terminal;
        client.type("while [ ! -e go ]; do sleep 0.05; done; i=0; while [ $i -lt 9000 ]; do "
                    "i=$((i+1)); echo \"row $i of many\"; done; printf '@end=%s;' $((2+2)); "
                    "touch finished\n");
        QTest::qWait(200);

        // Two others take all the room of the connection, and never stop printing.
        client.acknowledges = false;
        QStringList busy;
        for (int index = 0; index < 2; ++index) {
            client.open(daemon.root);
            busy.append(client.terminal);
            const qint64 from = client.offset;
            client.type("yes 'a line that is printed again and again'\n");
            QTRY_COMPARE_WITH_TIMEOUT(client.offset - from, limits.sessionUnacknowledged, wait);
        }
        const auto before = received(third);
        QFile go(daemon.root + "/go");
        QVERIFY(go.open(QIODevice::WriteOnly));
        // Without room for a single byte, its program goes on after a while and output is dropped.
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(daemon.root + "/finished"), wait);
        QCOMPARE(received(third), before);

        // It owes no answer, so the answers for the others must be enough to show it again.
        QHash<QString, QJsonObject> latest;
        for (const QJsonObject& event : std::as_const(client.outputs))
            latest.insert(event.value("terminal_id").toString(), event);
        client.acknowledges = true;
        for (const QString& terminal : std::as_const(busy)) {
            const QJsonObject event = latest.value(terminal);
            const auto bytes = QByteArray::fromBase64(event.value("data").toString().toLatin1());
            client.send("pty.ack", {{"terminal_id", terminal},
                                    {"attachment_id", event.value("attachment_id")},
                                    {"offset", event.value("offset").toInteger() + bytes.size()}});
        }
        const auto shown = [&client, &third] {
            QByteArray text;
            for (const QJsonObject& event : std::as_const(client.outputs)) {
                if (event.value("terminal_id") != third)
                    continue;
                if (event.value("reset").toBool())
                    text.clear();
                text += QByteArray::fromBase64(event.value("data").toString().toLatin1());
            }
            return text;
        };
        QTRY_VERIFY_WITH_TIMEOUT(received(third) > before, wait);
        QTRY_VERIFY2_WITH_TIMEOUT(shown().contains("row 9000 of many\r\n@end=4;"),
                                  shown().right(60).toPercentEncoding(" ;=@"), wait);
        const auto resets =
            std::count_if(client.resets.begin(), client.resets.end(), [&third](const auto& event) {
                return event.value("terminal_id") == third;
            });
        QCOMPARE(resets, 1);
    }

    // Output that never ends and answers of Git and Search share a slow link. The answers must not
    // wait for the output to stop, nor the output for the last answer.
    void outputAndLargeAnswersTakeTurns() {
        Daemon daemon;
        const auto git = [&daemon](const QStringList& arguments) {
            return QProcess::execute("git", QStringList{"-C", daemon.root, "-c", "user.name=Test",
                                                        "-c", "user.email=test@example.invalid"} +
                                                arguments) == 0;
        };
        QFile file(daemon.root + "/notes.md");
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("before\n") > 0);
        file.close();
        QVERIFY(git({"init", "-q"}) && git({"add", "."}) && git({"commit", "-qm", "Start"}));
        QVERIFY(file.open(QIODevice::WriteOnly) &&
                file.write(("needle " + QByteArray(92, 'x') + '\n').repeated(4'500)) > 0);
        file.close();
        Client client(daemon.endpoint());
        QVERIFY(client.call("workspace.register", {{"path", daemon.root}}).value("ok").toBool());
        client.open(daemon.root);
        client.type("stty -echo; PS1=; printf '@ready=%s;' $((1))\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("ready"), QByteArray("1"), wait);
        client.slowDown(1024 * 1024);
        client.type("yes 'a line that is printed again and again'\n");
        QTest::qWait(2'000); // The output fills what it may.

        const QString root = daemon.root;
        QStringList asked;
        const auto run = [&](const QStringList& arguments) {
            asked.append(client.send(
                "git.run",
                {{"path", root},
                 {"arguments", QJsonArray::fromStringList(
                                   QStringList{"--git-dir", root + "/.git", "--work-tree", root} +
                                   arguments)}}));
        };
        const QStringList status{"status", "--porcelain=v2", "-z", "--branch",
                                 "--untracked-files=all"};
        const QStringList difference{
            "diff", "--no-ext-diff",     "--no-color", "--submodule=short", "--find-renames",
            "--",   ":(literal)notes.md"};
        run(status);
        for (int count = 0; count < 6; ++count)
            run(difference);
        const QString search = QUuid::createUuid().toString(QUuid::WithoutBraces);
        asked.append(client.send(
            "search.start",
            {{"search_id", search}, {"path", root}, {"kind", "text"}, {"query", "needle"}}));
        asked.append(client.send("search.next", {{"search_id", search}, {"cursor", 0}}));
        run(status);
        const auto answered = [&] {
            const auto replies = client.replies();
            return std::all_of(asked.cbegin(), asked.cend(),
                               [&replies](const QString& id) { return replies.contains(id); });
        };
        QElapsedTimer clock;
        clock.start();
        qsizetype events = client.outputs.size();
        qint64 quiet = 0;
        qint64 longest = 0;
        while (!answered() && clock.elapsed() < 20'000) {
            QTest::qWait(10);
            if (client.outputs.size() != events) {
                events = client.outputs.size();
                quiet = clock.elapsed();
            }
            longest = std::max(longest, clock.elapsed() - quiet);
        }
        QVERIFY(answered());
        qsizetype differences = 0;
        for (const auto& id : std::as_const(asked)) {
            const auto reply = client.replies().value(id);
            QVERIFY2(reply.value("ok").toBool(), qPrintable(code(reply)));
            differences += reply.value("stdout_base64").toString().size() > 500'000 ? 1 : 0;
        }
        QCOMPARE(differences, 6);
        QCOMPARE(daemon.server->connectionCount(), 1);
        QVERIFY2(longest < 4'000, qPrintable(QStringLiteral("no output for %1 ms").arg(longest)));

        // Ctrl-C is read while answers still wait.
        asked.clear();
        for (int count = 0; count < 6; ++count)
            run(difference);
        QTest::qWait(300);
        clock.restart();
        QVERIFY(client.type("\x03").value("ok").toBool());
        QVERIFY2(clock.elapsed() < 5'000, qPrintable(QString::number(clock.elapsed())));
        QVERIFY(!answered());
        QTRY_VERIFY_WITH_TIMEOUT(answered(), 20'000);
        client.type("printf '@after=%s;' $((3+4))\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("after"), QByteArray("7"), wait);
        QVERIFY(client.inOrder);
    }

    // The others are older, always have more waiting than the room, and are answered in batches.
    void aTerminalOpenedAfterBusyOnesGetsItsTurn() {
        TerminalLimits limits;
        limits.historyBytes = 64 * 1024;
        limits.sessionUnacknowledged = 16 * 1024;
        limits.connectionUnacknowledged = 32 * 1024;
        limits.stallMs = 100;
        Daemon daemon(limits);
        Client client(daemon.endpoint());
        QStringList terminals;
        const auto start = [&](const QByteArray& command) {
            client.open(daemon.root);
            terminals.append(client.terminal);
            client.type("stty -echo; PS1=; printf '@ready=%s;' $((1))\n");
            QTRY_COMPARE_WITH_TIMEOUT(client.printed("ready"), QByteArray("1"), wait);
            client.output.clear();
            client.type(command);
        };
        const auto touch = [&daemon](const QString& name) {
            QFile file(daemon.root + '/' + name);
            return file.open(QIODevice::WriteOnly);
        };
        for (int index = 0; index < 2; ++index)
            start("while [ ! -e busy ]; do sleep 0.05; done; "
                  "yes 'a line that is printed again and again'\n");
        start("while [ ! -e go ]; do sleep 0.05; done; i=0; while [ $i -lt 2000 ]; do "
              "i=$((i+1)); echo \"row $i of many\"; done; printf '@end=%s;' $((2+2))\n");
        QCOMPARE(terminals.size(), 3);
        QTest::qWait(200);

        client.acknowledges = false;
        const qsizetype before = client.outputs.size();
        const auto sentTo = [&client, before](const QString& terminal) {
            QByteArray text;
            for (const QJsonObject& event : client.outputs.mid(before))
                if (event.value("terminal_id") == terminal)
                    text += QByteArray::fromBase64(event.value("data").toString().toLatin1());
            return text;
        };
        QVERIFY(touch("busy"));
        for (const QString& terminal : terminals.first(2))
            QTRY_COMPARE_WITH_TIMEOUT(sentTo(terminal).size(), limits.sessionUnacknowledged, wait);
        QVERIFY(touch("go"));

        // Each round answers all that one terminal has sent, after its history has filled up.
        const QString third = terminals.last();
        int rounds = 0;
        while (!sentTo(third).contains("@end=4;") && rounds < 30) {
            QTest::qWait(3 * limits.stallMs);
            const QString terminal = terminals.at(rounds++ % 3);
            for (qsizetype index = client.outputs.size() - 1; index >= 0; --index) {
                const QJsonObject event = client.outputs.at(index);
                if (event.value("terminal_id") != terminal)
                    continue;
                const auto bytes =
                    QByteArray::fromBase64(event.value("data").toString().toLatin1());
                client.send("pty.ack",
                            {{"terminal_id", terminal},
                             {"attachment_id", event.value("attachment_id")},
                             {"offset", event.value("offset").toInteger() + bytes.size()}});
                break;
            }
            // Its turn comes with the first answer, not after the others run out of output.
            if (rounds == 1)
                QTRY_VERIFY_WITH_TIMEOUT(!sentTo(third).isEmpty(), 2'000);
        }
        const QByteArray shown = sentTo(third);
        QVERIFY2(shown.contains("row 2000 of many\r\n@end=4;"),
                 (QByteArray::number(shown.size()) + " bytes after " + QByteArray::number(rounds) +
                  " rounds, at the end " + shown.right(60).toPercentEncoding(" ;=@"))
                     .constData());
        // The busy ones were not held up for it either.
        for (const QString& terminal : terminals.first(2))
            QVERIFY(sentTo(terminal).size() > 2 * limits.sessionUnacknowledged);
    }

    void aSequenceLongerThanTheHistoryReachesItsClient() {
        TerminalLimits limits;
        limits.historyBytes = 16 * 1024;
        limits.sessionUnacknowledged = 4 * 1024;
        Daemon daemon(limits);
        auto client = std::make_unique<Client>(daemon.endpoint());
        client->open(daemon.root);
        client->type("stty -echo; PS1=; printf '@ready=%s;' $((1))\n");
        QTRY_COMPARE_WITH_TIMEOUT(client->printed("ready"), QByteArray("1"), wait);
        client->type("printf '\\033]52;c;'; head -c 300000 /dev/zero | tr '\\0' A; "
                     "while [ ! -e go ]; do sleep 0.05; done; "
                     "printf '\\007@after=%s;' $((3+3))\n");
        // Counted from the sequence on: the folder in the prompt before it may hold an A too.
        const auto pasted = [&client] {
            const auto start = client->output.indexOf("\x1b]52;c;");
            return start < 0 ? 0 : client->output.mid(start).count('A');
        };
        QTRY_COMPARE_WITH_TIMEOUT(pasted(), 300'000, wait);
        QVERIFY(client->inOrder);
        QVERIFY(client->resets.isEmpty());

        // A client that lost its connection there reads on, one without a parser starts after it.
        const QString terminal = client->terminal;
        const qint64 offset = client->offset;
        client.reset();
        Client again(daemon.endpoint());
        const auto reply = again.attach({{"terminal_id", terminal}, {"offset", offset - 100}});
        QVERIFY(!reply.value("reset").toBool(true));
        QTRY_COMPARE_WITH_TIMEOUT(again.output, QByteArray(100, 'A'), wait);
        Client fresh(daemon.endpoint());
        QVERIFY(
            fresh.attach({{"terminal_id", terminal}, {"take_over", true}}).value("reset").toBool());
        QTest::qWait(300);
        QVERIFY(fresh.outputs.isEmpty());
        QFile go(daemon.root + "/go");
        QVERIFY(go.open(QIODevice::WriteOnly));
        QTRY_COMPARE_WITH_TIMEOUT(fresh.printed("after"), QByteArray("6"), wait);
        QVERIFY2(fresh.output.startsWith("@after="), fresh.output.left(40));
        QCOMPARE(fresh.resets.size(), 1);
        QVERIFY(fresh.inOrder);
    }

    void aNewClientGetsTheModesAndARepaint() {
        TerminalLimits limits;
        limits.historyBytes = 8 * 1024;
        Daemon daemon(limits);
        auto client = std::make_unique<Client>(daemon.endpoint());
        client->open(daemon.root);
        client->type(
            "exec sh -c 'trap \"printf @repaint=%s\\; \\$(stty size | tr \\\" \\\" x)\" "
            "WINCH; printf \"\\033[?1049h\\033[?1h\\033[?2004h\\033]2;drawing\\007\"; i=0; "
            "while [ $i -lt 2000 ]; do i=$((i+1)); printf \"\\033[1;3%dmr\303\251\" "
            "$((i % 8)); done; printf \"@full=%s;\" $((1)); while :; do sleep 0.05; done'\n");
        QTRY_COMPARE_WITH_TIMEOUT(client->printed("full"), QByteArray("1"), wait);
        const QString terminal = client->terminal;
        client.reset();
        Client again(daemon.endpoint());
        const auto reply = again.attach({{"terminal_id", terminal}});
        QVERIFY(reply.value("reset").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(again.printed("repaint").endsWith("24x80"), wait);
        QCOMPARE(again.resets.size(), 1);
        const auto reset = again.resets.first();
        const auto prologue = QByteArray::fromBase64(reset.value("prologue").toString().toLatin1());
        QVERIFY2(prologue.startsWith("\x1b[?1049h\x1b[?1h\x1b[?2004h"), prologue.toHex());
        QVERIFY2(prologue.contains("\x1b]2;drawing\x1b\\"), prologue.toHex());
        QVERIFY(reset.value("offset").toInteger() > 0);
        QVERIFY(reset.value("live_offset").toInteger() >= reset.value("offset").toInteger());
        // It starts with a whole sequence or character, never in the middle of one.
        QVERIFY2(again.output.startsWith("\x1b[1;3") || again.output.startsWith("r\xc3\xa9") ||
                     again.output.startsWith("\xc3\xa9"),
                 again.output.left(20).toHex());
    }

    void closingEndsWhatRunsInTheTerminal() {
        TerminalLimits limits;
        limits.hangUpGraceMs = 500;
        Daemon daemon(limits);
        Client client(daemon.endpoint());
        client.open(daemon.root);
        client.type(
            "sleep 1001 & printf '@plain=%s;' $!; "
            "sh -c 'trap : HUP TERM; while :; do sleep 0.2; done' & printf '@stubborn=%s;' $!; "
            "nohup sleep 1002 > /dev/null 2>&1 & printf '@nohup=%s;' $!; "
            "setsid sh -c 'echo $$ > own; exec sleep 1003' & "
            "printf '@shell=%s;' $$\n");
        QTRY_VERIFY_WITH_TIMEOUT(!client.printed("shell").isEmpty(), wait);
        QFile own(daemon.root + "/own");
        QTRY_VERIFY_WITH_TIMEOUT(own.exists() && own.size() > 0, wait);
        QVERIFY(own.open(QIODevice::ReadOnly));
        const qint64 separate = own.readAll().trimmed().toLongLong();
        const auto pid = [&client](const char* name) { return client.printed(name).toLongLong(); };
        const qint64 plain = pid("plain"), stubborn = pid("stubborn"), nohup = pid("nohup"),
                     shell = pid("shell");
        const auto cleanUp = qScopeGuard([&] {
            for (const qint64 one : {nohup, separate})
                if (one > 1)
                    ::kill(static_cast<pid_t>(one), SIGKILL);
        });
        for (const qint64 one : {plain, stubborn, nohup, shell, separate})
            QVERIFY2(one > 1 && alive(one), qPrintable(QString::number(one)));
        QTest::qWait(300); // The loop above has set its trap.

        QElapsedTimer timer;
        timer.start();
        QVERIFY(client.call("pty.close", client.target()).value("ok").toBool());
        QVERIFY2(timer.elapsed() >= 400, "the stubborn job must get its grace period");
        QVERIFY(!alive(shell));
        QVERIFY(!alive(plain));
        QTRY_VERIFY_WITH_TIMEOUT(!alive(stubborn), 1'000);
        // The user asked for these two to go on.
        QVERIFY(alive(nohup));
        QVERIFY(alive(separate));
        QCOMPARE(client.call("pty.list").value("terminals").toArray().size(), 0);
        QCOMPARE(code(client.call("pty.close", client.target())), QString("not_found"));
        QCOMPARE(daemon.terminals->openCount(), 0);
    }

    void theExitCodeStaysUntilTheTerminalIsClosed() {
        Daemon daemon;
        Client client(daemon.endpoint());
        client.open(daemon.root);
        client.type("printf '@last=%s;' $((5+5)); exit 7\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.exits.size(), 1, wait);
        QCOMPARE(client.exits.first().value("exit_code").toInt(), 7);
        QCOMPARE(client.exits.first().value("offset").toInteger(), client.offset);
        QCOMPARE(client.printed("last"), QByteArray("10"));
        QCOMPARE(code(client.type("x")), QString("terminal_exited"));
        const auto row = client.call("pty.list").value("terminals").toArray().first().toObject();
        QCOMPARE(row.value("state").toString(), QString("exited"));
        QCOMPARE(row.value("exit_code").toInt(), 7);

        Client later(daemon.endpoint());
        QVERIFY(later.attach({{"terminal_id", client.terminal}, {"take_over", true}})
                    .value("ok")
                    .toBool());
        QTRY_COMPARE_WITH_TIMEOUT(later.exits.size(), 1, wait);
        QCOMPARE(later.printed("last"), QByteArray("10"));

        Client killed(daemon.endpoint());
        killed.open(daemon.root);
        killed.type("kill -KILL $$\n");
        QTRY_COMPARE_WITH_TIMEOUT(killed.exits.size(), 1, wait);
        QCOMPARE(killed.exits.first().value("signal").toInt(), int(SIGKILL));
    }

    void openTerminalsHoldAnUpdate_data() {
        QTest::addColumn<QString>("operation");
        QTest::newRow("upgrade") << QStringLiteral("daemon.prepare_upgrade");
        QTest::newRow("stop") << QStringLiteral("daemon.stop_if_idle");
    }
    void openTerminalsHoldAnUpdate() {
        QFETCH(QString, operation);
        Daemon daemon;
        QSignalSpy shutdown(daemon.server.get(), &LocalIpcServer::shutdownRequested);
        Client client(daemon.endpoint());
        Client second(daemon.endpoint());
        client.open(daemon.root);
        const QJsonObject replacement{{"replacement_version", "999.0.0"}};
        auto refused = client.call(operation, replacement);
        QCOMPARE(code(refused), QString("daemon_busy"));
        QCOMPARE(refused.value("open_terminals").toInt(), 1);
        QCOMPARE(refused.value("error_message").toString(),
                 QString("1 terminal is open on this machine. Close it before FaifoEngine is "
                         "updated or stopped."));
        second.open(daemon.root);
        refused = client.call(operation, replacement);
        QCOMPARE(refused.value("open_terminals").toInt(), 2);
        QVERIFY(refused.value("error_message")
                    .toString()
                    .startsWith("2 terminals are open on this machine. Close them "));
        QCOMPARE(shutdown.size(), 0);

        // Closed, and exited but still listed: neither loses anything.
        QVERIFY(second.call("pty.close", second.target()).value("ok").toBool());
        client.type("exit\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.exits.size(), 1, wait);
        QVERIFY(client.call(operation, replacement).value("ok").toBool());
        QCOMPARE(shutdown.size(), 1);
    }

    void theNumberOfTerminalsIsLimited() {
        TerminalLimits limits;
        limits.sessions = 2;
        Daemon daemon(limits);
        Client first(daemon.endpoint());
        Client second(daemon.endpoint());
        Client third(daemon.endpoint());
        first.open(daemon.root);
        second.open(daemon.root);
        QCOMPARE(code(third.open(daemon.root)), QString("session_limit"));
        second.type("exit\n");
        QTRY_COMPARE_WITH_TIMEOUT(second.exits.size(), 1, wait);
        QVERIFY(third.open(daemon.root).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(second.detachments.size(), 1, wait);
        QCOMPARE(second.detachments.first().value("reason").toString(), QString("closed"));
        QCOMPARE(third.call("pty.list").value("terminals").toArray().size(), 2);
    }

    void onlyAnUnusedTerminalClosesByItself() {
        TerminalLimits limits;
        limits.detachedMs = 600;
        limits.sweepMs = 100;
        Daemon daemon(limits);
        Client client(daemon.endpoint());
        const auto count = [&client] {
            return client.call("pty.list").value("terminals").toArray().size();
        };
        client.open(daemon.root);
        client.type("printf '@ready=%s;' $((1))\n");
        QTRY_COMPARE_WITH_TIMEOUT(client.printed("ready"), QByteArray("1"), wait);
        QTest::qWait(1'500);
        QCOMPARE(count(), 1); // Attached.

        client.type("sh -c 'echo $$ > job; exec sleep 1004'\n");
        QFile job(daemon.root + "/job");
        QTRY_VERIFY_WITH_TIMEOUT(job.exists() && job.size() > 0, wait);
        QVERIFY(job.open(QIODevice::ReadOnly));
        const auto running = job.readAll().trimmed().toLongLong();
        QVERIFY(client.call("pty.detach", client.target()).value("ok").toBool());
        QTest::qWait(1'500);
        QCOMPARE(count(), 1); // A program runs, however long that takes.
        QVERIFY(alive(running));

        ::kill(static_cast<pid_t>(running), SIGTERM);
        QTRY_COMPARE_WITH_TIMEOUT(count(), 0, wait);
        QCOMPARE(daemon.terminals->openCount(), 0);

        // Another program in place of the shell is not an idle shell.
        client.open(daemon.root);
        client.type("printf '@pid=%s;' $$; exec sleep 1005\n");
        QTRY_VERIFY_WITH_TIMEOUT(!client.printed("pid").isEmpty(), wait);
        QTest::qWait(200);
        client.call("pty.detach", client.target());
        QTest::qWait(1'500);
        QCOMPARE(count(), 1);
        ::kill(client.printed("pid").toInt(), SIGTERM);
        QTRY_COMPARE_WITH_TIMEOUT(count(), 0, wait);
    }

    void stoppingTheDaemonEndsItsShells() {
        TerminalLimits limits;
        limits.hangUpGraceMs = 500;
        Daemon daemon(limits);
        Client client(daemon.endpoint());
        client.open(daemon.root);
        client.type("sh -c 'trap : HUP; while :; do sleep 0.2; done' & printf '@job=%s;' $!; "
                    "printf '@shell=%s;' $$\n");
        QTRY_VERIFY_WITH_TIMEOUT(!client.printed("shell").isEmpty(), wait);
        const auto job = client.printed("job").toLongLong();
        const auto shell = client.printed("shell").toLongLong();
        QVERIFY(alive(job) && alive(shell));
        QTest::qWait(200);
        daemon.server.reset();
        daemon.terminals.reset();
        QVERIFY(!alive(shell));
        QTRY_VERIFY_WITH_TIMEOUT(!alive(job), 1'000);
    }

    void aBusyTerminalLeavesRoomForTheOthers() {
        Daemon daemon;
        Client busy(daemon.endpoint());
        Client quiet(daemon.endpoint());
        busy.open(daemon.root);
        quiet.open(daemon.root);
        busy.type("yes 'a line that is printed again and again'\n");
        QTRY_VERIFY_WITH_TIMEOUT(busy.offset > 1024 * 1024, wait);
        busy.output.clear();
        QElapsedTimer timer;
        timer.start();
        quiet.type("printf '@quick=%s;' $((1))\n");
        QTRY_COMPARE_WITH_TIMEOUT(quiet.printed("quick"), QByteArray("1"), wait);
        QVERIFY2(timer.elapsed() < 2'000, qPrintable(QString::number(timer.elapsed())));
        // Ctrl-C reaches the program that prints all the time.
        busy.type("\x03");
        QTest::qWait(300);
        busy.type("printf '@stopped=%s;' $((1))\n");
        QTRY_COMPARE_WITH_TIMEOUT(busy.printed("stopped"), QByteArray("1"), wait);
        QVERIFY(busy.inOrder);
    }
};

QTEST_GUILESS_MAIN(MachineTerminalTest)
#include "MachineTerminalTest.moc"
