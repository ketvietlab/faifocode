#include "FakeCodex.h"
#include "FakeMachineBackend.h"
#include "FakeSshLink.h"
#include "MachineImageStage.h"
#include "SshFixture.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "agent/ProviderRuntimeStatus.h"
#include "ssh/SshMachineBackend.h"
#include "ssh/SshMachineStore.h"

#include <QClipboard>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QQuickItem>
#include <QQuickView>
#include <QRandomGenerator>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <QtEndian>

#include <chrono>
#include <memory>

// Images from the composer to a Linux machine (ADR 0144, ADR 0007, ADR 0122): a real faifoengine
// behind a loopback sshd takes them into its staging store and FakeCodex reads them there, so no
// provider quota is used. The composer's side runs against the states the manager reports.
using namespace faifocode;
using namespace faifocode::remote::ssh;
using namespace faifocode::remote::ssh::testing;
using faifocode::test::FakeMachineBackend;
using State = faifocode::remote::MachineBackend::ConnectionState;

namespace {

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

// Noise, so a PNG stays about as large as its pixels.
QString writeImage(const QString& path, const int side, const char* format = "PNG") {
    QImage image(side, side, QImage::Format_RGB32);
    for (int y = 0; y < side; ++y)
        QRandomGenerator::global()->fillRange(reinterpret_cast<quint32*>(image.scanLine(y)), side);
    image.convertTo(QImage::Format_RGB888);
    return image.save(path, format) ? path : QString{};
}

QVariantMap imageAttachment(const QString& path) { return {{"path", path}, {"image", true}}; }

// A machine window's conversations over SSH, as MainWindow composes them.
struct Machine {
    SshFixture fixture;
    QProcess daemon;
    std::unique_ptr<SshMachineStore> store;
    std::unique_ptr<SshMachineBackend> backend;
    std::unique_ptr<AgentSessionManager> manager;
    std::unique_ptr<QSignalSpy> changes;
    std::unique_ptr<QSignalSpy> accepted;
    std::unique_ptr<QSignalSpy> errors;
    QString worktree;

    ~Machine() {
        manager.reset();
        backend.reset();
        daemon.terminate();
        if (!daemon.waitForFinished(5000))
            daemon.kill();
        daemon.waitForFinished(5000);
    }
    bool start() {
        if (!fixture.start(true, false))
            return false;
        fixture.trust(fixture.hostKey);
        fixture.skip.clear();
        if (!QDir().mkpath(fixture.path("worktree")) ||
            !writeFakeCodex(fixture.path("fake-codex"), fixture.path("provider.log")))
            return false;
        worktree = QFileInfo(fixture.path("worktree")).canonicalFilePath();
        QFile::remove(fixture.path("local.token"));
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert("FAIFOCODE_DAEMON_DATA_DIR", fixture.path("data"));
        environment.insert("FAIFOCODE_FAKE_CODEX_LOG_INPUT", "1");
        environment.insert("FAIFOCODE_FAKE_CODEX_UNIQUE_TURNS", "1");
        daemon.setProcessEnvironment(environment);
        daemon.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        daemon.start(FAIFOCODE_TEST_DAEMON,
                     {"--socket", fixture.path("daemon.sock"), "--state",
                      fixture.path("data/daemon/journal.sqlite3"), "--token-file",
                      fixture.path("local.token"), "--codex", fixture.path("fake-codex"),
                      // Nothing there, so no CLI or sidecar this computer has is ever run.
                      "--claude", fixture.path("no-claude"), "--cursor", fixture.path("no-cursor"),
                      "--copilot", fixture.path("no-copilot"), "--antigravity",
                      fixture.path("no-antigravity")});
        fixture.own(daemon);
        if (!daemon.waitForStarted(5000) ||
            !QTest::qWaitFor(
                [this] {
                    return QFile::exists(fixture.path("daemon.sock")) &&
                           !readFile(fixture.path("local.token")).trimmed().isEmpty();
                },
                patience))
            return false;
        const SshTarget target{"fixture", {}, 0};
        store = std::make_unique<SshMachineStore>(fixture.path("machines.json"));
        if (!store->add(target))
            return false;
        backend = std::make_unique<SshMachineBackend>(
            target, store.get(), std::make_unique<SshTunnelLink>(target, fixture.options()));
        if (!connect())
            return false;
        auto* server = new CodexAppServer(backend->daemonClient());
        manager = std::make_unique<AgentSessionManager>(server);
        server->setParent(manager.get());
        manager->setRemoteHost(true);
        manager->activate(worktree);
        changes =
            std::make_unique<QSignalSpy>(manager.get(), &AgentSessionManager::imageSendChanged);
        accepted =
            std::make_unique<QSignalSpy>(manager.get(), &AgentSessionManager::imageSendAccepted);
        errors = std::make_unique<QSignalSpy>(manager.get(), &AgentSessionManager::errorOccurred);
        return QTest::qWaitFor([this] { return manager->isAvailable(); }, patience);
    }
    bool connect() {
        backend->connectToHost();
        return QTest::qWaitFor([this] { return backend->connectionState() == State::Connected; },
                               patience);
    }
    [[nodiscard]] QVariantMap state() const {
        return changes->isEmpty() ? QVariantMap{} : changes->last().at(2).toMap();
    }
    [[nodiscard]] QString error() const { return state().value("error").toString(); }
    // Every image the provider was given, in order, as it read them on the machine.
    [[nodiscard]] QStringList providerImages() const {
        QStringList paths;
        for (const QByteArray& line : readFile(fixture.path("provider.log")).split('\n')) {
            if (!line.startsWith("input:"))
                continue;
            for (const QJsonValue& block : QJsonDocument::fromJson(line.mid(6)).array())
                if (block.toObject().value("type") == "localImage")
                    paths.append(block.toObject().value("path").toString());
        }
        return paths;
    }
    // Guidance may wait behind a running tool, so Codex gets those images inline, not by path.
    [[nodiscard]] QList<QByteArray> steeredImages() const {
        const QString prefix = QStringLiteral("data:image/png;base64,");
        QList<QByteArray> images;
        for (const QByteArray& line : readFile(fixture.path("provider.log")).split('\n')) {
            if (!line.startsWith("steer-input:"))
                continue;
            for (const QJsonValue& block : QJsonDocument::fromJson(line.mid(12)).array())
                if (const QString url = block.toObject().value("url").toString();
                    block.toObject().value("type") == "image" && url.startsWith(prefix))
                    images.append(QByteArray::fromBase64(url.mid(prefix.size()).toLatin1()));
        }
        return images;
    }
    [[nodiscard]] int turns() const {
        int count = 0;
        for (const QByteArray& line : readFile(fixture.path("provider.log")).split('\n'))
            count += line.startsWith("turn:") ? 1 : 0;
        return count;
    }
    // The daemon's id of the conversation on screen.
    [[nodiscard]] QString session() const {
        for (const QVariant& conversation : manager->conversations(worktree))
            if (conversation.toMap().value("active").toBool())
                return conversation.toMap().value("sessionId").toString();
        return {};
    }
    [[nodiscard]] int userRows() const {
        int count = 0;
        for (const QVariant& row : manager->messages(worktree))
            count += row.toMap().value("kind") == "user" ? 1 : 0;
        return count;
    }
    void send(const QString& prompt, const QVariantList& attachments,
              const QVariantMap& options = {}) {
        manager->submitPrompt(worktree, prompt, options, attachments);
    }
};

// Another client of the machine's daemon. It blocks instead of running the event loop, so the
// window under test learns nothing of what it does until it returns.
class OtherDevice final {
  public:
    bool connect(const SshFixture& fixture) {
        socket_.connectToServer(fixture.path("daemon.sock"));
        return socket_.waitForConnected(5000) &&
               call("daemon.hello",
                    {{"token", QString::fromUtf8(readFile(fixture.path("local.token")).trimmed())},
                     {"client_id", "other-device"}})
                   .value("ok")
                   .toBool();
    }
    QJsonObject call(const QString& type, const QJsonObject& payload, const QString& session = {},
                     const qint64 generation = 0) {
        const QString id = QStringLiteral("other-%1").arg(++calls_);
        QJsonObject request{
            {"protocol_version", 0},
            {"message_id", id},
            {"message_type", type},
            {"sent_at", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"payload", payload}};
        if (!session.isEmpty()) {
            request.insert("session_id", session);
            request.insert("session_generation", generation);
        }
        const QByteArray body = QJsonDocument(request).toJson(QJsonDocument::Compact);
        QByteArray size(4, Qt::Uninitialized);
        qToBigEndian(quint32(body.size()), size.data());
        socket_.write(size + body);
        while (true) {
            while (buffer_.size() < 4 ||
                   buffer_.size() < 4 + qsizetype(qFromBigEndian<quint32>(buffer_.constData()))) {
                if (!socket_.waitForReadyRead(10000))
                    return {};
                buffer_.append(socket_.readAll());
            }
            const auto length = qsizetype(qFromBigEndian<quint32>(buffer_.constData()));
            const QJsonObject frame = QJsonDocument::fromJson(buffer_.mid(4, length)).object();
            buffer_.remove(0, 4 + length);
            if (frame.value("correlation_id").toString() == id)
                return frame.value("payload").toObject();
        }
    }
    // Stops the running turn and starts another; true once that one runs.
    bool replaceTurn(const QString& session, const qint64 generation) {
        const auto active = [&] {
            const QJsonObject window =
                call("session.transcript_window", {{"turn_limit", 1}}, session, generation);
            return window.value("state") == "running" ? window.value("active_turn_id").toString()
                                                      : QString{};
        };
        const QString first = active();
        call("session.interrupt", {}, session, generation);
        QDeadlineTimer deadline(patience);
        bool started = false;
        while (!first.isEmpty() && !deadline.hasExpired()) {
            if (!started)
                started = call("session.start_turn",
                               {{"prompt", "hang"},
                                {"client_message_id", QStringLiteral("next-%1").arg(calls_)}},
                               session, generation)
                              .value("ok")
                              .toBool();
            if (const QString now = active(); started && !now.isEmpty() && now != first)
                return true;
            QThread::msleep(50);
        }
        return false;
    }

  private:
    QLocalSocket socket_;
    QByteArray buffer_;
    int calls_{0};
};

// A window on a fake machine that takes staged images. What it says about its provider can be held.
struct AskedMachine {
    QTemporaryDir directory;
    QString name{
        QStringLiteral("faifocode-image-asked-%1").arg(QCoreApplication::applicationPid())};
    FakeDaemon daemon{name};
    std::unique_ptr<SshMachineStore> store;
    std::unique_ptr<SshMachineBackend> backend;
    std::unique_ptr<AgentSessionManager> manager;
    std::unique_ptr<QSignalSpy> changes;
    std::unique_ptr<QSignalSpy> accepted;

    static QJsonObject status(const QJsonArray& taken) {
        return {
            {"ok", true},
            {"providers", QJsonArray{QJsonObject{{"provider", "codex"}, {"capabilities", taken}}}}};
    }
    AskedMachine() {
        daemon.features.append("provider.runtime_status");
        daemon.capabilities = {"attachment.stage.begin", "attachment.stage.chunk",
                               "attachment.stage.commit", "attachment.stage.cancel",
                               "session.prepare/1"};
        daemon.answers["session.prepare"] = {
            {"ok", true}, {"session_id", "prepared-1"}, {"session_generation", 1}};
        daemon.answers["attachment.stage.begin"] = {{"ok", true}, {"revision", 1}};
        daemon.answers["attachment.stage.chunk"] = {{"ok", true}, {"accepted", true}};
        daemon.answers["attachment.stage.commit"] = {{"ok", true}, {"status", "ready"}};
    }
    ~AskedMachine() {
        manager.reset();
        backend.reset();
    }
    bool connect() {
        backend->connectToHost();
        return QTest::qWaitFor([this] { return backend->connectionState() == State::Connected; });
    }
    bool start() {
        const SshTarget target{"devbox", "dev", 2222};
        store = std::make_unique<SshMachineStore>(directory.filePath("machines.json"));
        if (!store->add(target))
            return false;
        backend = std::make_unique<SshMachineBackend>(target, store.get(),
                                                      std::make_unique<FakeLink>(name));
        if (!connect())
            return false;
        auto* server = new CodexAppServer(backend->daemonClient());
        manager = std::make_unique<AgentSessionManager>(server);
        server->setParent(manager.get());
        manager->setRemoteHost(true);
        manager->activate("/home/dev/app");
        changes =
            std::make_unique<QSignalSpy>(manager.get(), &AgentSessionManager::imageSendChanged);
        accepted =
            std::make_unique<QSignalSpy>(manager.get(), &AgentSessionManager::imageSendAccepted);
        if (!QTest::qWaitFor([this] { return manager->isAvailable(); }))
            return false;
        manager->providerStatus()->refresh();
        return true;
    }
    // Asks again and keeps the answer back.
    bool askAgain() {
        daemon.heldOperation = "provider.runtime_status";
        manager->providerStatus()->refresh();
        return QTest::qWaitFor([this] { return !daemon.held.isEmpty(); });
    }
    void send(const QString& image) {
        manager->submitPrompt("/home/dev/app", "look", {}, {imageAttachment(image)});
    }
    [[nodiscard]] QVariantMap state() const {
        return changes->isEmpty() ? QVariantMap{} : changes->last().at(2).toMap();
    }
};

#define START(machine)                                                                             \
    Machine machine;                                                                               \
    if (!machine.start()) {                                                                        \
        if (!machine.fixture.skip.isEmpty())                                                       \
            QSKIP(qPrintable(machine.fixture.skip));                                               \
        QFAIL("the machine did not start");                                                        \
    }

} // namespace

class MachineImageSendTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir files_;

  private slots:
    void initTestCase() {
        QVERIFY(files_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, files_.path());
        qputenv("FAIFOCODE_DAEMON_DATA_DIR", files_.filePath("daemon").toUtf8());
        qputenv("FAIFOCODE_DAEMON_SOCKET", files_.filePath("no-daemon").toUtf8());
        qputenv("FAIFOCODE_CONVERSATION_WORKTREES",
                files_.filePath("conversation-worktrees.sqlite").toUtf8());
    }

    void init() { QSettings().clear(); }

    // The first message of a conversation, a later one, and guidance for a running turn.
    void imagesReachTheProviderFromTheMachinesOwnStore() {
        START(machine)
        const QString photo = writeImage(files_.filePath("photo.png"), 200);
        const QString bitmap = writeImage(files_.filePath("shot.bmp"), 40, "BMP");
        const QString notes = files_.filePath("notes.txt");
        QVERIFY(writeFile(notes, "inline text\n"));
        machine.send("continue", {imageAttachment(photo), imageAttachment(bitmap),
                                  QVariantMap{{"path", notes}, {"image", false}}});
        QVERIFY(machine.state().value("active").toBool());
        QCOMPARE(machine.userRows(), 0);
        QTRY_VERIFY2_WITH_TIMEOUT(machine.accepted->size() == 1, qPrintable(machine.error()),
                                  patience);
        QCOMPARE(machine.accepted->first().at(2).toList().size(), 3);
        QVERIFY(machine.state().isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(machine.providerImages().size(), 2, patience);
        const QStringList first = machine.providerImages();
        QVERIFY(first.at(0) != photo && !first.at(0).startsWith(files_.path()));
        QCOMPARE(readFile(first.at(0)), readFile(photo));
        QVERIFY(readFile(first.at(1)).startsWith("\x89PNG"));
        QVERIFY(readFile(machine.fixture.path("provider.log")).contains("inline text"));
        QCOMPARE(machine.userRows(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!machine.manager->isRunning(machine.worktree), patience);
        QVERIFY(machine.errors->isEmpty());

        machine.send("hang", {imageAttachment(photo)});
        QTRY_VERIFY2_WITH_TIMEOUT(machine.accepted->size() == 2, qPrintable(machine.error()),
                                  patience);
        QTRY_COMPARE_WITH_TIMEOUT(machine.providerImages().size(), 3, patience);
        QVERIFY(machine.manager->isRunning(machine.worktree));

        QTRY_VERIFY2_WITH_TIMEOUT(
            [&] {
                if (machine.accepted->size() == 3)
                    return true;
                if (!machine.state().value("active").toBool())
                    machine.manager->steerPrompt(machine.worktree, "look at this",
                                                 {imageAttachment(photo)}, {});
                return false;
            }(),
            qPrintable(machine.error()), patience);
        QTRY_COMPARE_WITH_TIMEOUT(machine.steeredImages().size(), 1, patience);
        QCOMPARE(machine.steeredImages().first(), readFile(photo));
        QCOMPARE(machine.turns(), 2);
        // Guidance sent before the turn has its id is refused, and the loop above tries again.
        for (const QVariantList& error : *machine.errors)
            QVERIFY2(error.first().toString().contains("not ready for steering"),
                     qPrintable(error.first().toString()));
    }

    void limitsAreCheckedBeforeAnythingIsSent() {
        START(machine)
        QVariantList six;
        for (int index = 0; index < 6; ++index)
            six.append(imageAttachment(
                writeImage(files_.filePath(QStringLiteral("small-%1.png").arg(index)), 8)));
        machine.send("continue", six);
        QVERIFY2(machine.error().contains("up to 5 images"), qPrintable(machine.error()));
        QVERIFY(machine.state().value("images").toMap().contains(
            six.at(5).toMap().value("path").toString()));

        // Each fits, together they do not.
        QVariantList large;
        for (int index = 0; index < 3; ++index) {
            const QString path =
                writeImage(files_.filePath(QStringLiteral("large-%1.png").arg(index)), 2300);
            QVERIFY(QFileInfo(path).size() > 14 * 1024 * 1024);
            QVERIFY(QFileInfo(path).size() < 20 * 1024 * 1024);
            large.append(imageAttachment(path));
        }
        machine.send("continue", large);
        QTRY_VERIFY2_WITH_TIMEOUT(machine.error().contains("40 MB"), qPrintable(machine.error()),
                                  patience);

        const QString huge = files_.filePath("huge.png");
        QVERIFY(writeFile(huge, readFile(large.first().toMap().value("path").toString()) +
                                    QByteArray(8 * 1024 * 1024, 'x')));
        machine.send("continue", {imageAttachment(huge)});
        QTRY_VERIFY2_WITH_TIMEOUT(machine.error().contains("over 20 MB"),
                                  qPrintable(machine.error()), patience);
        QVERIFY(machine.state().value("images").toMap().contains(huge));

        const QString gone = files_.filePath("gone.png");
        machine.send("continue", {imageAttachment(gone)});
        QTRY_VERIFY2_WITH_TIMEOUT(machine.error().contains("gone.png can no longer be read"),
                                  qPrintable(machine.error()), patience);
        QCOMPARE(machine.turns(), 0);
        QCOMPARE(machine.userRows(), 0);
        QCOMPARE(machine.accepted->size(), 0);
        QVERIFY(!machine.manager->isRunning(machine.worktree));
    }

    void cancellingKeepsTheMessageBackAndTheNextOneGoes() {
        START(machine)
        const QString large = writeImage(files_.filePath("cancelled.png"), 1200);
        machine.send("continue", {imageAttachment(large)});
        QTRY_VERIFY_WITH_TIMEOUT(machine.state().value("progress").toDouble() > 0, patience);
        machine.manager->cancelImageSend(machine.worktree);
        QVERIFY(machine.state().isEmpty());
        QTest::qWait(500);
        QCOMPARE(machine.turns(), 0);
        QCOMPARE(machine.accepted->size(), 0);
        QCOMPARE(machine.userRows(), 0);
        QVERIFY(!machine.manager->isRunning(machine.worktree));

        machine.send("continue", {imageAttachment(large)});
        QTRY_VERIFY2_WITH_TIMEOUT(machine.accepted->size() == 1, qPrintable(machine.error()),
                                  patience);
        QTRY_COMPARE_WITH_TIMEOUT(machine.providerImages().size(), 1, patience);
        QCOMPARE(readFile(machine.providerImages().first()), readFile(large));
    }

    void aDroppedConnectionKeepsTheDraftAndSendsNothing() {
        START(machine)
        const QString large = writeImage(files_.filePath("dropped.png"), 1200);
        machine.send("continue", {imageAttachment(large)});
        QTRY_VERIFY_WITH_TIMEOUT(machine.state().value("progress").toDouble() > 0, patience);
        machine.backend->disconnectFromHost();
        QTRY_VERIFY2(machine.error().contains("connection to this machine was lost"),
                     qPrintable(machine.error()));
        QVERIFY(machine.error().contains("Your draft has been kept."));
        QVERIFY(!machine.state().value("active").toBool());
        machine.send("continue", {imageAttachment(large)});
        QCOMPARE(machine.accepted->size(), 0);

        QVERIFY(machine.connect());
        QTRY_VERIFY_WITH_TIMEOUT(machine.manager->isAvailable(), patience);
        QTest::qWait(500);
        QCOMPARE(machine.turns(), 0);
        machine.send("continue", {imageAttachment(large)});
        QTRY_VERIFY2_WITH_TIMEOUT(machine.accepted->size() == 1, qPrintable(machine.error()),
                                  patience);
        QTRY_COMPARE_WITH_TIMEOUT(machine.turns(), 1, patience);
        QCOMPARE(machine.providerImages().size(), 1);
    }

    // The message left and its answer never came: it is never sent twice, and never reported as
    // sent without its images.
    void aConnectionLostWhileSubmittingIsSettledAfterwards() {
        START(machine)
        const QString image = writeImage(files_.filePath("unanswered.png"), 60);
        const auto once = connect(
            machine.manager.get(), &AgentSessionManager::imageSendChanged, this,
            [&](const QString&, const QString&, const QVariantMap& state) {
                if (state.value("phase") == "submitting")
                    QTimer::singleShot(0, this, [&] { machine.backend->disconnectFromHost(); });
            });
        machine.send("continue", {imageAttachment(image)});
        QTRY_VERIFY_WITH_TIMEOUT(!machine.error().isEmpty() || !machine.accepted->isEmpty(),
                                 patience);
        disconnect(once);
        QVERIFY(machine.connect());
        QTest::qWait(1500);
        QVERIFY(machine.turns() <= 1);
        QCOMPARE(machine.providerImages().size(), machine.turns());
        if (machine.turns() == 0) {
            QCOMPARE(machine.accepted->size(), 0);
            machine.send("continue", {imageAttachment(image)});
            QTRY_VERIFY2_WITH_TIMEOUT(machine.accepted->size() == 1, qPrintable(machine.error()),
                                      patience);
        }
    }

    void anOlderDaemonSaysWhatIsMissing() {
        QTemporaryDir directory;
        const QString name =
            QStringLiteral("faifocode-image-send-%1").arg(QCoreApplication::applicationPid());
        FakeDaemon daemon(name);
        SshMachineStore store(directory.filePath("machines.json"));
        const SshTarget target{"devbox", "dev", 2222};
        QVERIFY(store.add(target));
        SshMachineBackend backend(target, &store, std::make_unique<FakeLink>(name));
        backend.connectToHost();
        QTRY_COMPARE(backend.connectionState(), State::Connected);
        auto* server = new CodexAppServer(backend.daemonClient());
        AgentSessionManager manager(server);
        server->setParent(&manager);
        manager.setRemoteHost(true);
        manager.activate("/home/dev/app");
        QTRY_VERIFY(manager.isAvailable());
        QSignalSpy changes(&manager, &AgentSessionManager::imageSendChanged);
        manager.submitPrompt("/home/dev/app", "look", {},
                             {imageAttachment(writeImage(files_.filePath("old.png"), 8))});
        QCOMPARE(changes.size(), 1);
        const QString error = changes.first().at(2).toMap().value("error").toString();
        QVERIFY2(error.contains("Update FaifoEngine on this machine"), qPrintable(error));
        QVERIFY(!daemon.requests.contains("session.start_turn"));
    }

    void aProviderThatTakesNoImagesSaysSo() {
        QTemporaryDir directory;
        const QString name =
            QStringLiteral("faifocode-image-refused-%1").arg(QCoreApplication::applicationPid());
        FakeDaemon daemon(name);
        daemon.features.append("provider.runtime_status");
        daemon.answers["provider.runtime_status"] = {
            {"ok", true},
            {"providers",
             QJsonArray{QJsonObject{{"provider", "codex"}, {"capabilities", QJsonArray{}}}}}};
        SshMachineStore store(directory.filePath("machines.json"));
        const SshTarget target{"devbox", "dev", 2222};
        QVERIFY(store.add(target));
        SshMachineBackend backend(target, &store, std::make_unique<FakeLink>(name));
        backend.connectToHost();
        QTRY_COMPARE(backend.connectionState(), State::Connected);
        auto* server = new CodexAppServer(backend.daemonClient());
        AgentSessionManager manager(server);
        server->setParent(&manager);
        manager.setRemoteHost(true);
        manager.activate("/home/dev/app");
        QTRY_VERIFY(manager.isAvailable());
        manager.providerStatus()->refresh();
        QTRY_VERIFY(manager.providerStatus()->refuses("codex", "images"));
        QSignalSpy changes(&manager, &AgentSessionManager::imageSendChanged);
        manager.submitPrompt("/home/dev/app", "look", {},
                             {imageAttachment(writeImage(files_.filePath("refused.png"), 8))});
        QCOMPARE(changes.size(), 1);
        const QString error = changes.first().at(2).toMap().value("error").toString();
        QVERIFY2(error.contains("Codex on this machine does not take images"), qPrintable(error));
        QVERIFY(error.contains("Your draft has been kept."));
        QVERIFY(!daemon.requests.contains("session.start_turn"));
    }

    // The machine answers what its provider takes only after the images arrived there: its first
    // answer, or a new one that differs from what it said before.
    void aLateAnswerAboutTheProviderIsWaitedFor_data() {
        QTest::addColumn<bool>("askedBefore");
        QTest::addColumn<QJsonArray>("capabilities");
        QTest::addColumn<bool>("sent");
        QTest::newRow("refuses") << false << QJsonArray{} << false;
        QTest::newRow("takes") << false << QJsonArray{"images"} << true;
        QTest::newRow("no longer takes") << true << QJsonArray{} << false;
        QTest::newRow("takes now") << true << QJsonArray{"images"} << true;
    }
    void aLateAnswerAboutTheProviderIsWaitedFor() {
        QFETCH(bool, askedBefore);
        QFETCH(QJsonArray, capabilities);
        QFETCH(bool, sent);
        AskedMachine machine;
        FakeDaemon& daemon = machine.daemon;
        // Before, it said the opposite.
        daemon.answers["provider.runtime_status"] =
            AskedMachine::status(sent ? QJsonArray{} : QJsonArray{"images"});
        if (!askedBefore)
            daemon.heldOperation = "provider.runtime_status";
        QVERIFY(machine.start());
        if (askedBefore) {
            auto* provider = machine.manager->providerStatus();
            QTRY_COMPARE(provider->refuses("codex", "images"), sent);
            QTRY_COMPARE(provider->supports("codex", "images"), !sent);
            QVERIFY(machine.askAgain());
        }
        QTRY_VERIFY(!daemon.held.isEmpty());
        daemon.answers["provider.runtime_status"] = AskedMachine::status(capabilities);
        machine.send(writeImage(files_.filePath("late.png"), 8));
        QTRY_VERIFY(daemon.requests.contains("attachment.stage.commit"));
        QTest::qWait(300);
        QVERIFY(machine.state().value("active").toBool());
        QVERIFY(!daemon.requests.contains("session.start_turn"));

        daemon.release();
        if (sent) {
            QTRY_VERIFY(daemon.requests.contains("session.start_turn"));
            return;
        }
        QTRY_VERIFY(!machine.state().value("active").toBool());
        const QString error = machine.state().value("error").toString();
        QVERIFY2(error.contains("Codex on this machine does not take images"), qPrintable(error));
        QVERIFY(error.contains("Your draft has been kept."));
        QTRY_VERIFY(daemon.requests.contains("session.prepare.cancel"));
        QVERIFY(!daemon.requests.contains("session.start_turn"));
    }

    // The images arrived, but the machine never says what its provider takes now: the message ends
    // with a reason, and an answer that comes later does not send it.
    void anAnswerThatNeverComesEndsTheMessage_data() {
        QTest::addColumn<bool>("lost");
        QTest::addColumn<QString>("reason");
        QTest::newRow("connection lost") << true << "connection to this machine was lost";
        QTest::newRow("no answer") << false << "did not say whether Codex takes images";
    }
    void anAnswerThatNeverComesEndsTheMessage() {
        QFETCH(bool, lost);
        QFETCH(QString, reason);
        AskedMachine machine;
        FakeDaemon& daemon = machine.daemon;
        daemon.answers["provider.runtime_status"] = AskedMachine::status({"images"});
        QVERIFY(machine.start());
        QTRY_VERIFY(machine.manager->providerStatus()->supports("codex", "images"));
        QVERIFY(machine.askAgain());
        if (!lost)
            machine.manager->setImageSendWait(std::chrono::milliseconds(400));
        const QString image = writeImage(files_.filePath("unsaid.png"), 8);
        machine.send(image);
        QTRY_VERIFY(daemon.requests.contains("attachment.stage.commit"));
        if (lost) {
            QTest::qWait(300);
            QVERIFY(machine.state().value("active").toBool());
            machine.backend->disconnectFromHost();
        }
        QTRY_VERIFY(!machine.state().value("active").toBool());
        const QString error = machine.state().value("error").toString();
        QVERIFY2(error.contains(reason), qPrintable(error));
        QVERIFY(error.contains("Your draft has been kept."));

        // Now it says yes, also to the question a new connection asks.
        daemon.release();
        if (lost) {
            QVERIFY(machine.connect());
            QTRY_VERIFY(machine.manager->isAvailable());
        }
        QTRY_VERIFY(!machine.manager->providerStatus()->isChecking());
        QTest::qWait(500);
        QVERIFY(!daemon.requests.contains("session.start_turn"));
        QCOMPARE(machine.accepted->size(), 0);

        machine.send(image);
        QTRY_VERIFY(daemon.requests.contains("session.start_turn"));
        QCOMPARE(daemon.requests.count("session.start_turn"), 1);
    }

    // The images arrived, but the conversation, opened again meanwhile, never finishes loading: the
    // message ends with a reason, and history that comes later does not send it.
    void historyThatNeverComesEndsTheMessage() {
        const QString path = "/home/dev/app";
        AskedMachine machine;
        FakeDaemon& daemon = machine.daemon;
        daemon.answers["provider.runtime_status"] = AskedMachine::status({"images"});
        daemon.answers["session.list"] = {
            {"ok", true},
            {"transcript_window_version", 1},
            {"sessions", QJsonArray{QJsonObject{{"session_id", "stored-1"},
                                                {"worktree_path", path},
                                                {"session_generation", 1},
                                                {"state", "ready"},
                                                {"last_event_cursor", 1}}}}};
        // The first read fails, which leaves the conversation open for a message.
        daemon.answers["session.transcript_window"] = {{"ok", false},
                                                       {"error_message", "The disk is busy."}};
        QVERIFY(machine.start());
        AgentSessionManager& manager = *machine.manager;
        QTRY_VERIFY(manager.providerStatus()->supports("codex", "images"));
        const auto history = [&](const char* key) { return manager.historyState(path).value(key); };
        QTRY_VERIFY(!history("error").toString().isEmpty() && !history("loading").toBool());

        daemon.heldOperation = "session.transcript_window";
        manager.setImageSendWait(std::chrono::milliseconds(400));
        const QString image = writeImage(files_.filePath("unread.png"), 8);
        machine.send(image);
        QVERIFY(machine.state().value("active").toBool());
        manager.activate(path);
        QTRY_VERIFY(!daemon.held.isEmpty());
        QTRY_VERIFY(daemon.requests.contains("attachment.stage.commit"));
        QTRY_VERIFY(!machine.state().value("active").toBool());
        QVERIFY(history("loading").toBool());
        const QString error = machine.state().value("error").toString();
        QVERIFY2(error.contains("did not finish loading the conversation"), qPrintable(error));
        QVERIFY(error.contains("Your draft has been kept."));
        QCOMPARE(machine.accepted->size(), 0);

        daemon.answers["session.transcript_window"] = {
            {"ok", true},
            {"transcript_window_version", 1},
            {"session_id", "stored-1"},
            {"session_generation", 1},
            {"events", QJsonArray{QJsonObject{{"event_type", "user.message"},
                                              {"payload", QJsonObject{{"text", "earlier"}}},
                                              {"cursor", 1},
                                              {"turn_sequence", 1},
                                              {"session_id", "stored-1"},
                                              {"session_generation", 1}}}},
            {"before_cursor", 1},
            {"has_more_before", false},
            {"snapshot_cursor", 1},
            {"projection_revision", 1},
            {"current_turn_sequence", 1},
            {"state", "ready"},
            {"pending_approvals", QJsonArray{}}};
        daemon.release();
        QTRY_COMPARE(manager.messages(path).size(), 1);
        QTRY_VERIFY(!history("loading").toBool());
        QTest::qWait(500);
        QVERIFY(!daemon.requests.contains("session.start_turn"));
        QCOMPARE(machine.accepted->size(), 0);

        machine.send(image);
        QTRY_VERIFY(daemon.requests.contains("session.start_turn"));
        QCOMPARE(daemon.requests.count("session.start_turn"), 1);
    }

    // A machine's connection outlives the window that used it. A message still on its way when the
    // window closes is nobody's any more, whether the connection then ends or the answer comes.
    void aMessageOnItsWayEndsWithItsWindow_data() {
        QTest::addColumn<bool>("answered");
        QTest::newRow("connection ends") << false;
        QTest::newRow("answered") << true;
    }
    void aMessageOnItsWayEndsWithItsWindow() {
        QFETCH(bool, answered);
        AskedMachine machine;
        FakeDaemon& daemon = machine.daemon;
        daemon.answers["session.list"] = {
            {"ok", true},
            {"transcript_window_version", 1},
            {"sessions", QJsonArray{QJsonObject{{"session_id", "stored-1"},
                                                {"worktree_path", "/home/dev/app"},
                                                {"session_generation", 2},
                                                {"state", "ready"},
                                                {"last_event_cursor", 1}}}}};
        daemon.answers["session.start_turn"] = {{"ok", true}, {"accepted", true}};
        daemon.heldOperation = "session.start_turn";
        QVERIFY(machine.start());
        auto* server = machine.manager->findChild<CodexAppServer*>();
        QVERIFY(server);
        // An unknown conversation has generation 1, so this waits for the list.
        QTRY_COMPARE(server->daemonSessionGeneration("stored-1"), 2);
        bool told = false;
        server->call("turn/start",
                     {{"threadId", "stored-1"},
                      {"input", QJsonArray{QJsonObject{{"type", "text"}, {"text", "look"}}}}},
                     [&told](const QJsonObject&, const QString&) { told = true; });
        QTRY_COMPARE(daemon.held.size(), 1);

        machine.manager.reset();
        if (answered) {
            // Answers come in order, so the one after it says that it was read.
            bool read = false;
            daemon.release();
            machine.backend->daemonClient()->call(
                "workspace.list", {}, {}, -1,
                [&read](const QJsonObject&, const QString&) { read = true; });
            QTRY_VERIFY(read);
        }
        machine.backend.reset();
        QVERIFY(!told);
    }

    // Guidance written for one turn never reaches the next, which another device started.
    void guidanceStaysWithItsTurn() {
        START(machine)
        machine.send("hang-until-stopped", {});
        QTRY_COMPARE_WITH_TIMEOUT(machine.turns(), 1, patience);
        const QString session = machine.session();
        QVERIFY(!session.isEmpty());
        const qint64 generation =
            machine.manager->findChild<CodexAppServer*>()->daemonSessionGeneration(session);
        OtherDevice other;
        QVERIFY(other.connect(machine.fixture));
        const QVariantList images{imageAttachment(writeImage(files_.filePath("turn.png"), 600))};
        // Until the turn has its id guidance is refused. Once it is taken the turn is replaced
        // before the event loop runs again, so before the first byte of the image leaves.
        bool replaced = false;
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                if (replaced)
                    return true;
                machine.manager->steerPrompt(machine.worktree, "for the first turn", images, {});
                if (machine.state().value("active").toBool())
                    replaced = other.replaceTurn(session, generation);
                return replaced;
            }(),
            patience);

        QTRY_VERIFY_WITH_TIMEOUT(!machine.state().value("active").toBool(), patience);
        QVERIFY2(machine.error().contains("before the images arrived and another one is running"),
                 qPrintable(machine.error()));
        QVERIFY(machine.error().contains("Your draft has been kept"));
        QCOMPARE(machine.accepted->size(), 0);
        QCOMPARE(machine.turns(), 2);
        QVERIFY(machine.steeredImages().isEmpty());
        QVERIFY(machine.manager->isRunning(machine.worktree));
    }

    // The turn is replaced once the window has decided to send: only the daemon can tell.
    void guidanceOnItsWayDoesNotReachTheNextTurn() {
        START(machine)
        machine.send("hang-until-stopped", {});
        QTRY_COMPARE_WITH_TIMEOUT(machine.turns(), 1, patience);
        const QString session = machine.session();
        QVERIFY(!session.isEmpty());
        const qint64 generation =
            machine.manager->findChild<CodexAppServer*>()->daemonSessionGeneration(session);
        OtherDevice other;
        QVERIFY(other.connect(machine.fixture));
        bool replaced = false;
        // Reported right before the guidance leaves; the window still knows the first turn only.
        connect(machine.manager.get(), &AgentSessionManager::imageSendChanged,
                machine.manager.get(),
                [&](const QString&, const QString&, const QVariantMap& state) {
                    if (!replaced && state.value("phase") == "submitting")
                        replaced = other.replaceTurn(session, generation);
                });
        const QVariantList images{imageAttachment(writeImage(files_.filePath("transit.png"), 64))};
        // Until the turn has its id guidance is refused.
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                if (!machine.state().value("active").toBool() && !replaced)
                    machine.manager->steerPrompt(machine.worktree, "for the first turn", images,
                                                 {});
                return replaced;
            }(),
            patience);
        QTRY_VERIFY_WITH_TIMEOUT(!machine.state().value("active").toBool(), patience);
        QVERIFY2(machine.error().contains("another one is running"), qPrintable(machine.error()));
        QVERIFY(machine.error().contains("Your draft has been kept"));
        QCOMPARE(machine.accepted->size(), 0);
        QCOMPARE(machine.turns(), 2);
        QVERIFY(machine.steeredImages().isEmpty());
    }

    // Guidance without images names its turn too. Refused, it stays in the composer with the
    // reason shown, and the next Send guides the turn that runs now.
    void textGuidanceForAReplacedTurnKeepsTheDraft() {
        START(machine)
        AgentSessionManager* manager = machine.manager.get();
        AgentWorkspaceView view;
        view.setActivePath(machine.worktree);
        view.setAgentAvailable(true);
        connect(
            manager, &AgentSessionManager::conversationsChanged, &view,
            [&view](const QString&, const QVariantList& items) { view.setConversations(items); });
        connect(manager, &AgentSessionManager::sessionStateChanged, &view,
                [&view](const QString&, const QString& title, const QString& status,
                        const bool running) { view.setSessionState(title, status, running); });
        connect(manager, &AgentSessionManager::steeringFinished, &view,
                &AgentWorkspaceView::finishSteering);
        connect(&view, &AgentWorkspaceView::steeringPromptSubmitted, manager,
                [&](const QString& prompt, const QVariantList& attachments,
                    const QString& displayText) {
                    manager->steerPrompt(machine.worktree, prompt, attachments, displayText);
                });
        view.setConversations(manager->conversations(machine.worktree));
        view.resize(1000, 700);
        view.show();
        QTRY_VERIFY(view.quickView()->rootObject());
        auto* root = view.quickView()->rootObject();
        auto* prompt = root->findChild<QQuickItem*>("agentPrompt");
        QVERIFY(prompt);
        const auto typed = [&] { return prompt->property("text").toString(); };
        const auto guided = [&](const QByteArray& words) {
            for (const QByteArray& line :
                 readFile(machine.fixture.path("provider.log")).split('\n'))
                if (line.startsWith("steer-input:") && line.contains(words))
                    return true;
            return false;
        };
        machine.send("hang-until-stopped", {});
        QTRY_COMPARE_WITH_TIMEOUT(machine.turns(), 1, patience);
        QTRY_VERIFY_WITH_TIMEOUT(view.sessionRunning(), patience);

        // The turn it names is running: it arrives and the composer empties. Until the turn has
        // its id guidance is refused, so this is sent again.
        prompt->setProperty("text", "guide the first turn");
        QElapsedTimer waited;
        waited.start();
        while (!typed().isEmpty() && waited.elapsed() < patience) {
            QVERIFY(QMetaObject::invokeMethod(root, "submitCurrentPrompt"));
            QTRY_VERIFY_WITH_TIMEOUT(!view.steeringPending(), patience);
            QTest::qWait(50);
        }
        QVERIFY(typed().isEmpty());
        QVERIFY(guided("guide the first turn"));

        // Another device replaces the turn, and Send follows before the window hears of it.
        const QString session = machine.session();
        QVERIFY(!session.isEmpty());
        OtherDevice other;
        QVERIFY(other.connect(machine.fixture));
        machine.errors->clear();
        prompt->setProperty("text", "only for the first turn");
        QVERIFY(other.replaceTurn(
            session, manager->findChild<CodexAppServer*>()->daemonSessionGeneration(session)));
        QVERIFY(QMetaObject::invokeMethod(root, "submitCurrentPrompt"));
        QVERIFY(view.steeringPending());
        QTRY_VERIFY_WITH_TIMEOUT(!view.steeringPending(), patience);
        QCOMPARE(machine.errors->size(), 1);
        const QString reason = machine.errors->first().first().toString();
        QVERIFY2(reason.contains("another one is running"), qPrintable(reason));
        QVERIFY2(reason.contains("Your draft has been kept"), qPrintable(reason));
        QCOMPARE(typed(), QStringLiteral("only for the first turn"));
        QVERIFY(!guided("only for the first turn"));
        for (const QVariant& row : manager->messages(machine.worktree))
            QVERIFY(row.toMap().value("body").toString() != "only for the first turn");

        // Once the window knows the new turn, the same draft goes to it.
        waited.start();
        while (!typed().isEmpty() && waited.elapsed() < patience) {
            QVERIFY(QMetaObject::invokeMethod(root, "submitCurrentPrompt"));
            QTRY_VERIFY_WITH_TIMEOUT(!view.steeringPending(), patience);
            QTest::qWait(50);
        }
        QVERIFY(typed().isEmpty());
        QVERIFY(guided("only for the first turn"));
        QCOMPARE(machine.turns(), 2);
    }

    // The composer and the manager together: a text file taken out while the images are sent.
    void aRemovedTextFileIsNotSent() {
        START(machine)
        const QString image = writeImage(files_.filePath("kept.png"), 1200);
        const QString secret = files_.filePath("secret.txt");
        const QString later = files_.filePath("later.txt");
        QVERIFY(writeFile(secret, "withdrawn text\n"));
        QVERIFY(writeFile(later, "added later\n"));
        AgentWorkspaceView view;
        view.setActivePath(machine.worktree);
        AgentSessionManager* manager = machine.manager.get();
        connect(
            manager, &AgentSessionManager::conversationsChanged, &view,
            [&view](const QString&, const QVariantList& items) { view.setConversations(items); });
        view.setConversations(manager->conversations(machine.worktree));
        view.setAgentAvailable(true);
        connect(manager, &AgentSessionManager::imageSendChanged, &view,
                &AgentWorkspaceView::setImageSendState);
        connect(manager, &AgentSessionManager::imageSendAccepted, &view,
                &AgentWorkspaceView::acceptImageSend);
        connect(&view, &AgentWorkspaceView::configuredPromptSubmitted, manager,
                [&](const QString& prompt, const QVariantMap& options,
                    const QVariantList& attachments) {
                    manager->submitPrompt(machine.worktree, prompt, options, attachments);
                });
        connect(&view, &AgentWorkspaceView::imageSendCancelRequested, manager,
                [&] { manager->cancelImageSend(machine.worktree); });
        view.addAttachments({image, secret});
        QCOMPARE(view.attachments().size(), 2);
        view.submitConfiguredPrompt("continue", {});
        QVERIFY(machine.state().value("active").toBool());
        // What was added after Send is not part of the message.
        view.addAttachments({later});
        view.removeAttachment(2);
        QVERIFY(machine.state().value("active").toBool());
        view.removeAttachment(1);
        QVERIFY(machine.state().isEmpty());
        QTest::qWait(500);
        QCOMPARE(machine.turns(), 0);
        QCOMPARE(view.attachments().size(), 1);

        view.submitConfiguredPrompt("continue", {});
        QTRY_VERIFY2_WITH_TIMEOUT(machine.accepted->size() == 1, qPrintable(machine.error()),
                                  patience);
        QTRY_COMPARE_WITH_TIMEOUT(machine.providerImages().size(), 1, patience);
        QVERIFY(!readFile(machine.fixture.path("provider.log")).contains("withdrawn text"));
        QTRY_VERIFY(view.attachments().isEmpty());
    }

    // The stage as a unit: one failure ends it once, and discard takes everything back.
    void aStageThatFailsTakesEverythingBack() {
        FakeMachineBackend backend("machine", remote::MachineBackend::Route::Ssh);
        backend.features = {remote::MachineBackend::Feature::Attachments,
                            remote::MachineBackend::Feature::SessionPreparation};
        backend.answer = [](const FakeMachineBackend::Call& call, QJsonObject* result,
                            QString* error) {
            if (call.operation == "prepareSession")
                *result = {{"session_id", "prepared-1"}, {"session_generation", 1}};
            else if (call.operation == "attachment.stage.begin") {
                *result = {{"error_code", "attachment_draft_limit"}};
                *error = "Too many attachments.";
            }
        };
        auto* stage =
            new remote::MachineImageStage(&backend, {{"/a.png", "a.png", "image/png", "bytes"},
                                                     {"/b.png", "b.png", "image/png", "bytes"}});
        stage->setNewConversation("/home/dev/app", {{"provider", "codex"}});
        QSignalSpy failed(stage, &remote::MachineImageStage::failed);
        QSignalSpy ready(stage, &remote::MachineImageStage::ready);
        QSignalSpy discarded(stage, &remote::MachineImageStage::discarded);
        stage->start({}, 1);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(failed.first().at(0).toString(), QStringLiteral("/a.png"));
        QCOMPARE(failed.first().at(2).toString(), QStringLiteral("attachment_draft_limit"));
        QCOMPARE(ready.size(), 0);
        QVERIFY(stage->isPrepared());
        // Not connected: it waits instead of leaving the preparation behind.
        backend.setState(State::Offline);
        stage->discard();
        QCOMPARE(backend.calls("cancelPreparedSession").size(), 0);
        backend.setState(State::Connected);
        QTRY_COMPARE(discarded.size(), 1);
        QVERIFY(discarded.first().first().toBool());
        QCOMPARE(backend.calls("cancelPreparedSession").size(), 1);
    }

    void theComposerShowsProgressErrorsAndKeepsTheDraft() {
        AgentWorkspaceView view;
        view.setActivePath(files_.path());
        const QString path = view.activePath();
        view.setAgentAvailable(true);
        view.setConversations({QVariantMap{{"id", "first"}, {"title", "first"}, {"active", true}}});
        view.setSessionState("first", "Ready", false);
        view.resize(1000, 700);
        view.show();
        QTest::qWait(100);
        auto* root = view.quickView()->rootObject();
        QVERIFY(root);
        auto* prompt = root->findChild<QQuickItem*>("agentPrompt");
        auto* sendButton = root->findChild<QQuickItem*>("sendButton");
        auto* status = root->findChild<QQuickItem*>("imageSendStatus");
        auto* cancel = root->findChild<QQuickItem*>("imageSendCancel");
        QVERIFY(prompt && sendButton && status && cancel);
        QVERIFY(!status->isVisible());
        const QString image = writeImage(files_.filePath("composer.png"), 8);
        view.addAttachments({image});
        prompt->setProperty("text", "Match this");
        QSignalSpy submitted(&view, &AgentWorkspaceView::configuredPromptSubmitted);
        QSignalSpy cancelled(&view, &AgentWorkspaceView::imageSendCancelRequested);
        QVERIFY(QMetaObject::invokeMethod(root, "submitCurrentPrompt"));
        QCOMPARE(submitted.size(), 1);
        const QVariantMap uploading{
            {"active", true},
            {"phase", "uploading"},
            {"progress", 0.4},
            {"images", QVariantMap{{image, QVariantMap{{"progress", 0.4}}}}}};
        view.setImageSendState(path, "first", uploading);
        QTRY_VERIFY(status->isVisible());
        QVERIFY(status->property("text").toString().contains("40%"));
        QVERIFY(cancel->isVisible());
        QVERIFY(!sendButton->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(root, "submitCurrentPrompt"));
        QCOMPARE(submitted.size(), 1);
        QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
        QCOMPARE(cancelled.size(), 1);
        // Removing the image does the same.
        view.removeAttachment(0);
        QCOMPARE(cancelled.size(), 2);
        view.addAttachments({image});
        // Once the message itself is on its way nothing can be taken out of it.
        QVariantMap submitting = uploading;
        submitting["phase"] = "submitting";
        view.setImageSendState(path, "first", submitting);
        view.removeAttachment(0);
        QCOMPARE(view.attachments().size(), 1);
        QCOMPARE(cancelled.size(), 2);

        view.setImageSendState(
            path, "first",
            {{"active", false},
             {"error", "It failed. Your draft has been kept."},
             {"images", QVariantMap{{image, QVariantMap{{"error", "It failed."}}}}}});
        QVERIFY(status->property("text").toString().startsWith("It failed."));
        QVERIFY(!cancel->isVisible());
        QVERIFY(sendButton->isEnabled());
        QCOMPARE(prompt->property("text").toString(), QStringLiteral("Match this"));
        QCOMPARE(view.attachments().size(), 1);

        QVERIFY(QMetaObject::invokeMethod(root, "submitCurrentPrompt"));
        view.setImageSendState(path, "first", uploading);
        // Accepted while another conversation is shown: only the first one's draft goes.
        view.setConversations(
            {QVariantMap{{"id", "second"}, {"title", "second"}, {"active", true}}});
        view.setSessionState("second", "Ready", false);
        QVERIFY(!status->isVisible());
        prompt->setProperty("text", "Another draft");
        view.acceptImageSend(path, "first", {imageAttachment(image)});
        view.setImageSendState(path, "first", {});
        QCOMPARE(prompt->property("text").toString(), QStringLiteral("Another draft"));
        view.setConversations({QVariantMap{{"id", "first"}, {"title", "first"}, {"active", true}}});
        view.setSessionState("first", "Ready", false);
        QCOMPARE(prompt->property("text").toString(), QString());
        QVERIFY(view.attachments().isEmpty());

        // A dropped file arrives as a URL and a pasted image as pixels; both are sent like a
        // chosen file.
        view.addAttachments({QUrl::fromLocalFile(image).toString()});
        QImage pixels(8, 8, QImage::Format_RGB32);
        pixels.fill(Qt::blue);
        QGuiApplication::clipboard()->setImage(pixels);
        QVERIFY(view.pasteClipboardImage());
        QCOMPARE(view.attachments().size(), 2);
        QCOMPARE(view.attachments().first().toMap().value("path").toString(), image);
        for (const QVariant& attachment : view.attachments())
            QVERIFY(attachment.toMap().value("image").toBool());
    }
};

QTEST_MAIN(MachineImageSendTest)
#include "MachineImageSendTest.moc"
