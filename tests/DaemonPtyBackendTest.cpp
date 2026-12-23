// A terminal of another machine (pty/1) over a DaemonClient and a fake daemon.
#include "terminal/DaemonPtyBackend.h"

#include "DaemonClient.h"
#include "terminal/TerminalSession.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <algorithm>
#include <memory>

namespace {

using faifocode::PtyBackend;
using faifocode::remote::DaemonClient;
using faifocode::remote::DaemonPtyBackend;

// Connecting again takes DaemonClient a few seconds.
constexpr int patience = 20'000;

QString base64(const QByteArray& bytes) { return QString::fromLatin1(bytes.toBase64()); }

// Answers like the daemon does for one terminal, "t1". `held` types get no answer until release().
class FakeDaemon final : public QObject {
  public:
    explicit FakeDaemon(const QString& path) : path_(path) {
        connect(&server_, &QLocalServer::newConnection, this, [this] {
            while (QLocalSocket* socket = server_.nextPendingConnection()) {
                ++connections;
                buffer_.clear();
                socket_ = socket;
                connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QLocalSocket::readyRead, this, [this, socket] { read(socket); });
            }
        });
        listen();
    }
    void listen() { listening = server_.listen(path_); }
    void drop() {
        server_.close();
        waiting_.clear();
        if (socket_)
            socket_->abort();
    }
    [[nodiscard]] QList<QJsonObject> sent(const QString& type) const {
        QList<QJsonObject> payloads;
        for (const QJsonObject& request : requests)
            if (request.value("message_type").toString() == type)
                payloads.append(request.value("payload").toObject());
        return payloads;
    }
    [[nodiscard]] int count(const QString& type) const { return int(sent(type).size()); }
    void event(const QString& type, QJsonObject payload, const QString& attachmentId = {}) {
        payload.insert("terminal_id", "t1");
        payload.insert("attachment_id", attachmentId.isEmpty() ? attachment() : attachmentId);
        write({{"message_type", type}, {"payload", payload}});
    }
    void output(const qint64 offset, const QByteArray& bytes, QJsonObject more = {}) {
        more.insert("offset", offset);
        more.insert("rows", 24);
        more.insert("columns", 80);
        more.insert("data", base64(bytes));
        event("pty.output", more);
    }
    void release() {
        held.clear();
        for (const QJsonObject& request : std::exchange(waiting_, {}))
            answer(request);
    }
    [[nodiscard]] QString attachment() const { return QStringLiteral("a%1").arg(attachments_); }

    bool listening{false};
    int connections{0};
    QStringList held;
    QJsonArray features{"pty/1", "pty.close_checked/1"};
    // Merged into the answer of that type.
    QHash<QString, QJsonObject> answers;
    // How many bytes of input there is room for.
    qint64 room{1 << 30};
    QByteArray input;
    QList<QJsonObject> requests;

  private:
    void read(QLocalSocket* socket) {
        buffer_.append(socket->readAll());
        while (buffer_.size() >= 4) {
            const auto size = qsizetype(qFromBigEndian<quint32>(buffer_.constData()));
            if (buffer_.size() < size + 4)
                return;
            const auto request = QJsonDocument::fromJson(buffer_.mid(4, size)).object();
            buffer_.remove(0, size + 4);
            requests.append(request);
            if (held.contains(request.value("message_type").toString()))
                waiting_.append(request);
            else
                answer(request);
        }
    }
    void answer(const QJsonObject& request) {
        const QString type = request.value("message_type").toString();
        const QJsonObject asked = request.value("payload").toObject();
        QJsonObject payload{{"ok", true}};
        if (type == "daemon.hello") {
            payload.insert("protocol_minor", 1);
            payload.insert("features", features);
        } else if (type == "pty.open" || type == "pty.attach") {
            ++attachments_;
            payload = {{"ok", true},
                       {"terminal_id", "t1"},
                       {"attachment_id", attachment()},
                       {"reset", false},
                       {"offset", asked.value("offset").toInteger()},
                       {"live_offset", asked.value("offset").toInteger()},
                       {"input_offset", input.size()},
                       {"shell", "/bin/bash"}};
        } else if (type == "pty.write") {
            const QByteArray data =
                QByteArray::fromBase64(asked.value("data").toString().toLatin1());
            const bool gap = asked.value("offset").toInteger() != input.size();
            if (gap || data.size() > room) {
                payload = {{"ok", false},
                           {"error_code", gap ? "input_gap" : "input_full"},
                           {"error_message", "refused"}};
            } else {
                input += data;
                room -= data.size();
            }
            payload.insert("input_offset", input.size());
        }
        const QJsonObject more = answers.value(type);
        for (auto it = more.begin(); it != more.end(); ++it)
            payload.insert(it.key(), it.value());
        write({{"correlation_id", request.value("message_id")}, {"payload", payload}});
    }
    void write(const QJsonObject& envelope) {
        if (!socket_)
            return;
        const QByteArray body = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
        QByteArray frame(4, Qt::Uninitialized);
        qToBigEndian<quint32>(static_cast<quint32>(body.size()), frame.data());
        socket_->write(frame + body);
        socket_->flush();
    }

    QString path_;
    QLocalServer server_;
    QPointer<QLocalSocket> socket_;
    QByteArray buffer_;
    QList<QJsonObject> waiting_;
    int attachments_{0};
};

} // namespace

class DaemonPtyBackendTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        QVERIFY(directory_.isValid());
        const QString token = directory_.filePath("local.token");
        QFile file(token);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        QCOMPARE(file.write(QByteArray(43, 'k')), qint64(43));
        file.close();
        qputenv("FAIFOCODE_DAEMON_SOCKET", directory_.filePath("fake.sock").toUtf8());
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", token.toUtf8());
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    }

    void init() {
        daemon_ = std::make_unique<FakeDaemon>(directory_.filePath("fake.sock"));
        QVERIFY(daemon_->listening);
        client_ = std::make_unique<DaemonClient>();
    }
    void cleanup() {
        backend_.reset();
        client_.reset();
        daemon_.reset();
    }

    void opensAndShowsOutput() {
        open();
        QCOMPARE(daemon_->sent("pty.open").first(), (QJsonObject{{"path", "/srv/repo"},
                                                                 {"rows", 30},
                                                                 {"columns", 100},
                                                                 {"shell_integration", true}}));
        QCOMPARE(backend_->shellPath(), QStringLiteral("/bin/bash"));
        QCOMPARE(backend_->machineName(), QStringLiteral("box"));
        QSignalSpy output(backend_.get(), &PtyBackend::outputReceived);
        daemon_->output(0, "hello");
        daemon_->output(5, " world");
        QTRY_COMPARE(output.size(), 2);
        QCOMPARE(output.at(1).first().toByteArray(), QByteArray(" world"));
        // Small output is acknowledged together.
        QTRY_COMPARE(daemon_->count("pty.ack"), 1);
        QCOMPARE(daemon_->sent("pty.ack").first().value("offset").toInteger(), 11);
    }

    void outputOfAnotherAttachmentIsNotShown() {
        open();
        QSignalSpy output(backend_.get(), &PtyBackend::outputReceived);
        daemon_->event("pty.output", {{"offset", 0}, {"data", base64("old")}}, "a0");
        daemon_->output(0, "mine");
        QTRY_COMPARE(output.size(), 1);
        QCOMPARE(output.first().first().toByteArray(), QByteArray("mine"));
    }

    void saysWhyItCannotOpen_data() {
        QTest::addColumn<QJsonArray>("features");
        QTest::addColumn<QJsonObject>("answer");
        QTest::addColumn<QString>("reason");
        QTest::newRow("old daemon") << QJsonArray{} << QJsonObject{} << "Update FaifoEngine";
        // It would end a shell that another window has taken since.
        QTest::newRow("daemon that closes for anyone")
            << QJsonArray{"pty/1"} << QJsonObject{} << "Update FaifoEngine";
        QTest::newRow("refused") << QJsonArray{"pty/1", "pty.close_checked/1"}
                                 << QJsonObject{{"ok", false},
                                                {"error_code", "session_limit"},
                                                {"error_message", "Close one first."}}
                                 << "Close one first.";
    }
    void saysWhyItCannotOpen() {
        QFETCH(QJsonArray, features);
        QFETCH(QJsonObject, answer);
        QFETCH(QString, reason);
        daemon_->features = features;
        daemon_->answers.insert("pty.open", answer);
        connectClient();
        QSignalSpy failed(start(), &PtyBackend::failed);
        QVERIFY(failed.isEmpty());
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY2(failed.first().first().toString().contains(reason),
                 qPrintable(failed.first().first().toString()));
        QVERIFY(!backend_->isRunning());
        QCOMPARE(daemon_->count("pty.open"), answer.isEmpty() ? 0 : 1);
        QCOMPARE(daemon_->count("pty.close"), 0);
    }

    void failsAtOnceWithoutAConnection() {
        daemon_->drop();
        QSignalSpy failed(start(), &PtyBackend::failed);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.first().first().toString(), QStringLiteral("box is not connected."));
        // The request must not open a shell when the machine is back.
        daemon_->listen();
        connectClient();
        QCOMPARE(daemon_->count("pty.open"), 0);
    }

    void aKeyDoesNotWaitBehindOtherCalls() {
        open();
        daemon_->held = {"git.status"};
        for (int i = 0; i < 40; ++i)
            client_->call("git.status", {{"path", QString::number(i)}}, {}, -1, {});
        backend_->write("k");
        QTRY_COMPARE(daemon_->input, QByteArray("k"));
        QVERIFY(daemon_->count("git.status") < 40);
        daemon_->release();
    }

    void inputWaitsInOrderForAProgramThatDoesNotRead() {
        open();
        QByteArray typed;
        for (int i = 0; typed.size() < 700'000; ++i)
            typed += QByteArray::number(i) + ' ';
        daemon_->room = 100'000;
        backend_->write(typed);
        backend_->write("end");
        QTRY_VERIFY(daemon_->input.size() > 90'000);
        QTest::qWait(300);
        QVERIFY(daemon_->input.size() <= 100'000);
        daemon_->room = 1 << 30;
        QTRY_COMPARE_WITH_TIMEOUT(daemon_->input.size(), typed.size() + 3, patience);
        QCOMPARE(daemon_->input, typed + "end");
    }

    void aPasteThatCannotFitIsRefusedWhole() {
        open();
        QSignalSpy message(backend_.get(), &PtyBackend::messageRequested);
        backend_->write(QByteArray(9 * 1024 * 1024, 'x'));
        QCOMPARE(message.size(), 1);
        backend_->write("k");
        QTRY_COMPARE(daemon_->input, QByteArray("k"));
    }

    void theShellOutlivesTheConnection() {
        open();
        QSignalSpy output(backend_.get(), &PtyBackend::outputReceived);
        QSignalSpy replay(backend_.get(), &PtyBackend::replayReceived);
        QSignalSpy replayEnded(backend_.get(), &PtyBackend::replayEnded);
        QSignalSpy lost(backend_.get(), &PtyBackend::connectionLost);
        QSignalSpy restored(backend_.get(), &PtyBackend::connectionRestored);
        daemon_->output(0, "before");
        QTRY_COMPARE(output.size(), 1);
        const QString attachment = daemon_->attachment();
        daemon_->drop();
        QTRY_COMPARE(lost.size(), 1);
        QVERIFY(backend_->isRunning());
        // Not typed a minute later.
        backend_->write("rm\n");
        backend_->resize(40, 120);
        daemon_->answers.insert("pty.attach", {{"live_offset", 10}, {"paste_open", true}});
        daemon_->listen();
        QTRY_COMPARE_WITH_TIMEOUT(restored.size(), 1, patience);
        QCOMPARE(daemon_->count("pty.open"), 1);
        QJsonObject attach = daemon_->sent("pty.attach").first();
        QVERIFY(!attach.take("client_id").toString().isEmpty());
        QCOMPARE(attach.take("attempt").toInt(), 1);
        QCOMPARE(attach, (QJsonObject{{"terminal_id", "t1"},
                                      {"offset", 6},
                                      {"rows", 40},
                                      {"columns", 120},
                                      {"previous_attachment_id", attachment}}));
        // Four bytes were written while nobody was there, the rest is new.
        daemon_->output(6, "gapslive");
        QTRY_COMPARE(output.size(), 2);
        QCOMPARE(output.last().first().toByteArray(), QByteArray("live"));
        // The first one, without bytes, only says that old output is coming.
        QCOMPARE(replay.size(), 2);
        QCOMPARE(replay.first().first().toByteArray(), QByteArray());
        QCOMPARE(replay.last().first().toByteArray(), QByteArray("gaps"));
        QCOMPARE(replayEnded.size(), 1);
        // Only the end of the paste that was cut off.
        QTRY_COMPARE(daemon_->input, QByteArray("\x1b[201~"));
    }

    void startsOverWhenTheMissedOutputIsGone() {
        open();
        QList<faifocode::PtyReplay> replays;
        QByteArray replayed;
        connect(backend_.get(), &PtyBackend::replayReceived, this,
                [&](const QByteArray& bytes, const faifocode::PtyReplay& replay) {
                    replays.append(replay);
                    replayed += bytes;
                });
        QSignalSpy output(backend_.get(), &PtyBackend::outputReceived);
        QSignalSpy restored(backend_.get(), &PtyBackend::connectionRestored);
        daemon_->answers.insert("pty.attach", {{"reset", true}, {"offset", 900}});
        daemon_->drop();
        daemon_->listen();
        QTRY_COMPARE_WITH_TIMEOUT(restored.size(), 1, patience);
        daemon_->output(900, "kept",
                        {{"reset", true}, {"prologue", base64("modes ")}, {"live_offset", 904}});
        daemon_->output(904, "new");
        QTRY_COMPARE(output.size(), 1);
        QCOMPARE(replayed, QByteArray("modes kept"));
        QCOMPARE(replays.size(), 3);
        QVERIFY(!replays.at(0).reset && replays.at(1).reset && !replays.at(2).reset);
        QCOMPARE(replays.at(2).columns, 80);
        QTRY_COMPARE(daemon_->sent("pty.ack").value(0).value("offset").toInteger(), 907);
    }

    // Re-run follows takesInput(). The prompt on the screen is an old one until then.
    void noInputIsTakenBeforeLateOldOutput_data() {
        QTest::addColumn<bool>("returns");
        QTest::addColumn<bool>("reset");
        QTest::newRow("back, missed output") << true << false;
        QTest::newRow("back, from the start") << true << true;
        QTest::newRow("new window, missed output") << false << false;
        QTest::newRow("new window, from the start") << false << true;
    }
    void noInputIsTakenBeforeLateOldOutput() {
        QFETCH(bool, returns);
        QFETCH(bool, reset);
        connectClient();
        faifocode::TerminalSession session(
            nullptr, std::make_unique<DaemonPtyBackend>(client_.get(), "box",
                                                        returns ? QString() : QString("t1")));
        QList<bool> whenTold;
        const auto note = [&] { whenTold.append(session.takesInput()); };
        connect(&session, &faifocode::TerminalSession::started, this, note);
        connect(&session, &faifocode::TerminalSession::connectionRestored, this, note);
        const QJsonObject old{{"reset", reset}, {"live_offset", 4}};
        if (!returns)
            daemon_->answers.insert("pty.attach", old);
        QVERIFY(session.start("/srv/repo"));
        QTRY_COMPARE(whenTold.size(), 1);
        if (returns) {
            QVERIFY(session.takesInput());
            daemon_->answers.insert("pty.attach", old);
            daemon_->drop();
            QTRY_VERIFY(!session.takesInput());
            daemon_->listen();
            QTRY_COMPARE_WITH_TIMEOUT(whenTold.size(), 2, patience);
        }
        QVERIFY(!whenTold.last());
        QTest::qWait(100);
        QVERIFY(session.isRunning());
        QVERIFY(!session.takesInput());

        QJsonObject first;
        if (reset)
            first = {{"reset", true}, {"prologue", ""}, {"live_offset", 4}};
        daemon_->output(0, "ol", first);
        QTRY_VERIFY(session.cellAt(0, 1).chars[0] == uint32_t('l'));
        QVERIFY(!session.takesInput());
        daemon_->output(2, "d$");
        QTRY_VERIFY(session.takesInput());
    }

    // The connection is lost again before the first old byte, and then there is none to read.
    void oldOutputThatNeverComesDoesNotHoldInputBack() {
        connectClient();
        faifocode::TerminalSession session(
            nullptr, std::make_unique<DaemonPtyBackend>(client_.get(), "box", "t1"));
        QSignalSpy restored(&session, &faifocode::TerminalSession::connectionRestored);
        QSignalSpy started(&session, &faifocode::TerminalSession::started);
        daemon_->answers.insert("pty.attach", {{"reset", true}});
        QVERIFY(session.start("/srv/repo"));
        QTRY_COMPARE(started.size(), 1);
        QVERIFY(!session.takesInput());
        daemon_->answers.clear();
        daemon_->drop();
        daemon_->listen();
        QTRY_COMPARE_WITH_TIMEOUT(restored.size(), 1, patience);
        QVERIFY(session.takesInput());
    }

    void asksForEverythingWhenOutputIsMissing() {
        open();
        QSignalSpy output(backend_.get(), &PtyBackend::outputReceived);
        daemon_->output(50, "later");
        QTRY_COMPARE(daemon_->count("pty.attach"), 1);
        QVERIFY(output.isEmpty());
        QVERIFY(!daemon_->sent("pty.attach").first().contains("offset"));
    }

    void saysThatTheTerminalIsGone() {
        open();
        QSignalSpy failed(backend_.get(), &PtyBackend::failed);
        daemon_->answers.insert("pty.attach", {{"ok", false}, {"error_code", "not_found"}});
        daemon_->drop();
        daemon_->listen();
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, patience);
        QVERIFY(failed.first().first().toString().contains("has ended"));
        // "New terminal" opens another one.
        QString error;
        QSignalSpy started(backend_.get(), &PtyBackend::started);
        QVERIFY(backend_->start("/srv/repo", 24, 80, error));
        QTRY_COMPARE(started.size(), 1);
        QCOMPARE(daemon_->count("pty.open"), 2);
    }

    void anotherWindowTakesTheTerminal() {
        open();
        QSignalSpy failed(backend_.get(), &PtyBackend::failed);
        daemon_->event("pty.detached", {{"reason", "taken_over"}});
        QTRY_COMPARE(failed.size(), 1);
        QVERIFY(failed.first().first().toString().contains("another window"));
        backend_.reset();
        QTest::qWait(100);
        QCOMPARE(daemon_->count("pty.close"), 0);
    }

    void theShellExits_data() {
        QTest::addColumn<int>("signal");
        QTest::addColumn<int>("code");
        QTest::newRow("exit code") << 0 << 3;
        QTest::newRow("signal") << 9 << -1;
    }
    void theShellExits() {
        QFETCH(int, signal);
        QFETCH(int, code);
        open();
        QSignalSpy exited(backend_.get(), &PtyBackend::exited);
        daemon_->event("pty.exited", {{"offset", 0}, {"exit_code", 3}, {"signal", signal}});
        QTRY_COMPARE(exited.size(), 1);
        QCOMPARE(exited.first().first().toInt(), code);
        QVERIFY(!backend_->isRunning());
        // The machine need not keep it.
        QTRY_COMPARE(daemon_->count("pty.close"), 1);
    }

    void resizesOnlyWhenTheGridChanges() {
        open();
        backend_->resize(30, 100);
        backend_->resize(1, 5'000);
        QTRY_COMPARE(daemon_->count("pty.resize"), 1);
        QCOMPARE(daemon_->sent("pty.resize").first().value("rows").toInt(), 2);
        QCOMPARE(daemon_->sent("pty.resize").first().value("columns").toInt(), 2'000);
    }

    void aClosedTabEndsTheShellAndAClosedWindowLeavesIt() {
        open();
        backend_->detach();
        QTRY_COMPARE(daemon_->count("pty.detach"), 1);
        QCOMPARE(daemon_->count("pty.close"), 0);

        // The next window takes it up, and its tab is closed.
        backend_ = std::make_unique<DaemonPtyBackend>(client_.get(), "box", "t1");
        QSignalSpy started(start(), &PtyBackend::started);
        QTRY_COMPARE(started.size(), 1);
        QCOMPARE(daemon_->count("pty.open"), 1);
        backend_->stop();
        QTRY_COMPARE(daemon_->count("pty.close"), 1);
    }

    void aTabClosedWhileOpeningLeavesNoShell_data() {
        QTest::addColumn<bool>("stops");
        QTest::newRow("tab closed") << true;
        QTest::newRow("window closed") << false;
    }
    void aTabClosedWhileOpeningLeavesNoShell() {
        QFETCH(bool, stops);
        connectClient();
        daemon_->held = {"pty.open"};
        start();
        QTRY_COMPARE(daemon_->count("pty.open"), 1);
        if (stops)
            backend_->stop();
        backend_.reset();
        daemon_->release();
        QTRY_COMPARE(daemon_->count("pty.close"), 1);
        QCOMPARE(daemon_->sent("pty.close").first().value("terminal_id").toString(),
                 QStringLiteral("t1"));
    }

    // The daemon tells this window, which names itself, from another one that came in between.
    void aLostAnswerTakesNothingFromAnotherWindow() {
        open();
        QSignalSpy failed(backend_.get(), &PtyBackend::failed);
        const QString attachment = daemon_->attachment();
        daemon_->held = {"pty.attach"};
        daemon_->drop();
        daemon_->listen();
        QTRY_COMPARE_WITH_TIMEOUT(daemon_->count("pty.attach"), 1, patience);
        daemon_->drop();
        daemon_->held.clear();
        daemon_->answers.insert("pty.attach", {{"ok", false},
                                               {"error_code", "attached_elsewhere"},
                                               {"error_message", "Open in another window."}});
        daemon_->listen();
        QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, patience);
        QCOMPARE(failed.first().first().toString(), QStringLiteral("Open in another window."));
        const auto attaches = daemon_->sent("pty.attach");
        QCOMPARE(attaches.size(), 2);
        for (const QJsonObject& attach : attaches) {
            QVERIFY(!attach.contains("take_over"));
            QCOMPARE(attach.value("previous_attachment_id").toString(), attachment);
            QCOMPARE(attach.value("client_id"), attaches.first().value("client_id"));
        }
        QVERIFY(!attaches.first().value("client_id").toString().isEmpty());
        QVERIFY(attaches.at(1).value("attempt").toInt() > attaches.at(0).value("attempt").toInt());
        backend_->stop();
        QTest::qWait(100);
        QCOMPARE(daemon_->count("pty.close"), 0);
    }

    void aTabClosedWhileAttachingWaitsForTheAnswer_data() {
        QTest::addColumn<QJsonObject>("answer");
        QTest::addColumn<int>("closed");
        QTest::newRow("attached") << QJsonObject{} << 1;
        QTest::newRow("another window's")
            << QJsonObject{{"ok", false},
                           {"error_code", "attached_elsewhere"},
                           {"error_message", "Open in another window."}}
            << 0;
    }
    void aTabClosedWhileAttachingWaitsForTheAnswer() {
        QFETCH(QJsonObject, answer);
        QFETCH(int, closed);
        connectClient();
        daemon_->held = {"pty.attach"};
        daemon_->answers.insert("pty.attach", answer);
        backend_ = std::make_unique<DaemonPtyBackend>(client_.get(), "box", "t1");
        start();
        QTRY_COMPARE(daemon_->count("pty.attach"), 1);
        backend_->stop();
        backend_.reset();
        QTest::qWait(100);
        QCOMPARE(daemon_->count("pty.close"), 0);
        daemon_->release();
        QTRY_COMPARE(daemon_->count("pty.close"), closed);
        QTest::qWait(100);
        QCOMPARE(daemon_->count("pty.close"), closed);
        if (closed > 0)
            QCOMPARE(daemon_->sent("pty.close").first().value("attachment_id").toString(),
                     daemon_->attachment());
    }

    // The daemon ends the shell only while no other window has it.
    void aTabClosedWithoutAConnectionSaysWhichTerminalItHad_data() {
        QTest::addColumn<bool>("attaching");
        QTest::newRow("disconnected") << false;
        QTest::newRow("attaching again") << true;
    }
    void aTabClosedWithoutAConnectionSaysWhichTerminalItHad() {
        QFETCH(bool, attaching);
        open();
        QSignalSpy lost(backend_.get(), &PtyBackend::connectionLost);
        const QString attachment = daemon_->attachment();
        daemon_->held = {"pty.attach"};
        daemon_->drop();
        QTRY_COMPARE(lost.size(), 1);
        if (attaching) {
            daemon_->listen();
            QTRY_COMPARE_WITH_TIMEOUT(daemon_->count("pty.attach"), 1, patience);
        }
        backend_->stop();
        if (attaching)
            daemon_->drop();
        daemon_->listen();
        QTRY_COMPARE_WITH_TIMEOUT(daemon_->count("pty.close"), 1, patience);
        const QJsonObject close = daemon_->sent("pty.close").first();
        QCOMPARE(close.value("terminal_id").toString(), QStringLiteral("t1"));
        QCOMPARE(close.value("attachment_id").toString(), attachment);
        QVERIFY(!close.value("client_id").toString().isEmpty());
        if (attaching)
            QCOMPARE(close.value("client_id"),
                     daemon_->sent("pty.attach").first().value("client_id"));
    }

  private:
    void connectClient() {
        client_->call("remote.status", {}, {}, -1, {});
        QTRY_VERIFY_WITH_TIMEOUT(client_->isReady(), patience);
    }
    DaemonPtyBackend* start() {
        if (!backend_)
            backend_ = std::make_unique<DaemonPtyBackend>(client_.get(), "box");
        QString error;
        [[maybe_unused]] const bool accepted = backend_->start("/srv/repo", 30, 100, error);
        return backend_.get();
    }
    void open() {
        connectClient();
        QSignalSpy started(start(), &PtyBackend::started);
        QTRY_COMPARE(started.size(), 1);
        QVERIFY(backend_->isRunning());
    }

    QTemporaryDir directory_;
    std::unique_ptr<FakeDaemon> daemon_;
    std::unique_ptr<DaemonClient> client_;
    std::unique_ptr<DaemonPtyBackend> backend_;
};

QTEST_GUILESS_MAIN(DaemonPtyBackendTest)
#include "DaemonPtyBackendTest.moc"
