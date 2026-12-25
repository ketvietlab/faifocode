// A Claude API key saved in Settings must not reach the engine's state directory, its log or the
// relay, even when Claude rejects it and repeats it in the error. The turns run the shipped
// sidecar with a stand-in SDK; the key is made up at run time and never printed.
#include "DaemonClient.h"
#include "cloud-privacy/CloudPrivacyTestAccess.h"
#include "cloud-privacy/FakeTransport.h"
#include "cloud-privacy/MemoryCredentials.h"
#include "ipc/LocalIpcServer.h"
#include "providers/ClaudeAdapter.h"
#include "providers/ClaudeCredentials.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"

#include <QDir>
#include <QDirIterator>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>

using namespace faifocode::daemon;
using Access = CloudPrivacyTestAccess;

namespace {
const QString eventsPath = QStringLiteral("/v2/events:append");
const QString heartbeatPath = QStringLiteral("/v2/daemon/heartbeat");
const QString commandId = QStringLiteral("phone-turn");
const QString ackPath = QStringLiteral("/v2/commands/phone-turn/ack");

// Claude refuses the key and repeats it wherever an error can carry text.
const char* const rejectingSdk = R"JS(
export function query({ prompt, options }) {
  const key = options.env?.ANTHROPIC_API_KEY ?? '';
  return {
    async interrupt() {},
    close() {},
    async *[Symbol.asyncIterator]() {
      for await (const message of prompt) {
        const session_id = 'fixture-history';
        const rejected = `401 authentication_error: invalid x-api-key ${key}`;
        yield { type: 'system', subtype: 'init', session_id, apiKeySource: key };
        process.stderr.write(`${rejected}\n`);
        if (JSON.stringify(message.message).includes('mode:throw'))
          throw new Error(rejected);
        yield { type: 'assistant', session_id, isApiErrorMessage: true, error: rejected,
          message: { id: `answer-${message.uuid}`, model: '<synthetic>',
            content: [{ type: 'text', text: rejected }] } };
        yield { type: 'result', subtype: 'success', is_error: true, session_id,
          user_message_uuid: message.uuid, result: rejected, errors: [rejected] };
      }
    },
  };
}
)JS";

// What must be found nowhere: the random part of the key, so a cut prefix hides nothing.
class Scan {
  public:
    explicit Scan(const QString& secret) : utf8_(secret.toUtf8()), base64_(utf8_.toBase64()) {
        utf16_ = QByteArray(reinterpret_cast<const char*>(secret.utf16()), secret.size() * 2);
    }
    void bytes(const QString& place, const QByteArray& value) {
        const qsizetype found =
            value.count(utf8_) + value.count(utf16_) + value.count(base64_.chopped(4));
        if (found > 0)
            hits[place] += found;
    }
    void directory(const QString& label, const QString& path) {
        QDirIterator files(path, QDir::Files | QDir::Hidden | QDir::System,
                           QDirIterator::Subdirectories);
        while (files.hasNext()) {
            const QString name = files.next();
            QFile file(name);
            if (!file.open(QIODevice::ReadOnly)) {
                unreadable << QDir(path).relativeFilePath(name);
                continue;
            }
            const QString place = label + QLatin1Char(':') + QDir(path).relativeFilePath(name);
            ++filesRead;
            bytes(place, name.toUtf8() + '\n' + file.readAll());
        }
    }
    [[nodiscard]] bool found(const QString& prefix) const {
        const auto places = hits.keys();
        return std::any_of(places.cbegin(), places.cend(),
                           [&](const QString& place) { return place.startsWith(prefix); });
    }
    // Places and counts only: never the text that matched.
    [[nodiscard]] QByteArray report() const {
        QStringList lines;
        for (auto it = hits.cbegin(); it != hits.cend(); ++it)
            lines << QStringLiteral("%1 x%2").arg(it.key()).arg(it.value());
        return lines.join(QStringLiteral(", ")).toUtf8();
    }
    QMap<QString, qsizetype> hits;
    QStringList unreadable;
    int filesRead{0};

  private:
    QByteArray utf8_;
    QByteArray base64_;
    QByteArray utf16_;
};

// Anthropic's 401 with the key echoed in the body and in Qt's error text.
class Rejection : public QNetworkReply {
  public:
    Rejection(const QNetworkRequest& request, QObject* parent) : QNetworkReply(parent) {
        body_ = "invalid x-api-key " + request.rawHeader("x-api-key");
        setRequest(request);
        setUrl(request.url());
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 401);
        setError(AuthenticationRequiredError, QString::fromUtf8(body_));
        open(QIODevice::ReadOnly);
        QTimer::singleShot(0, this, [this] {
            setFinished(true);
            emit finished();
        });
    }
    void abort() override {}
    qint64 readData(char* data, qint64 maximum) override {
        const qint64 size = qMin<qint64>(maximum, body_.size());
        memcpy(data, body_.constData(), size_t(size));
        body_.remove(0, size);
        return size;
    }

  private:
    QByteArray body_;
};
class Anthropic : public QNetworkAccessManager {
  public:
    int requests{0};
    QNetworkReply* createRequest(Operation, const QNetworkRequest& request, QIODevice*) override {
        ++requests;
        return new Rejection(request, this);
    }
};

// The engine's log: everything Qt logs while it lives. Nothing is passed on, so a leak found by
// the scan is not also printed into the test output.
class EngineLog {
  public:
    EngineLog() {
        lines().clear();
        previous_ = qInstallMessageHandler(
            [](QtMsgType, const QMessageLogContext&, const QString& message) {
                const QMutexLocker lock(&mutex());
                lines().append(message.toUtf8() + '\n');
            });
    }
    ~EngineLog() { restore(); }
    void restore() {
        if (previous_)
            qInstallMessageHandler(std::exchange(previous_, nullptr));
    }
    [[nodiscard]] QByteArray text() const {
        const QMutexLocker lock(&mutex());
        return lines();
    }

  private:
    static QByteArray& lines() {
        static QByteArray value;
        return value;
    }
    static QMutex& mutex() {
        static QMutex value;
        return value;
    }
    QtMessageHandler previous_{nullptr};
};

bool write(const QString& path, const QByteArray& content) {
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly) &&
           file.write(content) == content.size();
}

// The shipped sidecar sources next to the stand-in SDK. `redacting` false removes the sidecar's
// redaction, to show that the scan then finds the key.
QString stageSidecar(const QString& directory, bool redacting) {
    const QDir source(QStringLiteral(FAIFOCODE_SIDECAR_SOURCE));
    for (const QString& name : source.entryList({"*.mjs"}, QDir::Files)) {
        QFile file(source.filePath(name));
        if (!file.open(QIODevice::ReadOnly))
            return {};
        QByteArray content = file.readAll();
        if (!redacting && name == "authentication.mjs") {
            const QByteArray signature = "export function redact(value) {";
            if (!content.contains(signature))
                return {};
            content.replace(signature, signature + "\n  return value;");
        }
        if (!write(QDir(directory).filePath(name), content))
            return {};
    }
    const auto sdk = QDir(directory).filePath("node_modules/@anthropic-ai/claude-agent-sdk");
    if (!write(sdk + "/package.json", R"({"type":"module","exports":"./sdk.mjs"})") ||
        !write(sdk + "/sdk.mjs", rejectingSdk))
        return {};
    return QDir(directory).filePath("index.mjs");
}

int completedTurns(const LocalJournal& journal) {
    int count = 0;
    for (const auto& session : journal.sessions())
        for (const auto value : journal.eventsAfter(session.id, session.generation, 0))
            count += value.toObject().value("event_type") == "turn.completed";
    return count;
}
} // namespace

class ClaudeKeyPrivacyTest : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        if (QStandardPaths::findExecutable("node").isEmpty())
            QSKIP("Node.js is needed to run the Claude sidecar");
    }
    void init() { r03::resetCredentials(); }

    // The scan reports a key planted in a file, in either encoding the engine writes text in.
    void theScanFindsAPlantedKey() {
        QTemporaryDir directory;
        const QString secret = QUuid::createUuid().toString(QUuid::Id128);
        QVERIFY(write(directory.filePath("clean.log"), "nothing to see"));
        Scan clean(secret);
        clean.directory("state", directory.path());
        QCOMPARE(clean.filesRead, 1);
        QVERIFY(clean.hits.isEmpty());
        QVERIFY(write(directory.filePath("nested/.utf8"), "x sk-ant-" + secret.toUtf8() + " x"));
        QVERIFY(
            write(directory.filePath("utf16"),
                  QByteArray(reinterpret_cast<const char*>(secret.utf16()), secret.size() * 2)));
        QVERIFY(write(directory.filePath("base64"), secret.toUtf8().toBase64()));
        Scan planted(secret);
        planted.directory("state", directory.path());
        QCOMPARE(planted.hits.keys(),
                 (QStringList{"state:base64", "state:nested/.utf8", "state:utf16"}));
    }

    void aRejectedKeyStaysOutOfStateLogAndRelay_data() {
        QTest::addColumn<bool>("redacting");
        QTest::newRow("shipped") << true;
        QTest::newRow("redaction-removed") << false;
    }
    void aRejectedKeyStaysOutOfStateLogAndRelay() {
        QFETCH(bool, redacting);
        QTemporaryDir state, outside;
        QVERIFY(state.isValid() && outside.isValid());
        const QString secret =
            QUuid::createUuid().toString(QUuid::Id128) + QUuid::createUuid().toString(QUuid::Id128);
        const QString key = QStringLiteral("sk-ant-api03-") + secret;
        Scan scan(secret);
        const QString sidecar = stageSidecar(outside.filePath("sidecar"), redacting);
        QVERIFY(!sidecar.isEmpty());

        // No account or credential of this machine is visible to the sidecar.
        QList<QPair<QByteArray, QByteArray>> saved;
        for (const QString& name : QProcess::systemEnvironment()) {
            const QByteArray variable = name.section('=', 0, 0).toUtf8();
            if (variable.startsWith("ANTHROPIC_") || variable.startsWith("CLAUDE")) {
                saved.append({variable, qgetenv(variable.constData())});
                qunsetenv(variable.constData());
            }
        }
        QVERIFY(QDir().mkpath(outside.filePath("claude-config")));
        const QByteArray socketPath = outside.filePath("ipc").toUtf8();
        const QByteArray token(32, 'x');
        QVERIFY(write(outside.filePath("local.token"), token));
        QVERIFY(QFile::setPermissions(outside.filePath("local.token"),
                                      QFileDevice::ReadOwner | QFileDevice::WriteOwner));
        qputenv("CLAUDE_CONFIG_DIR", outside.filePath("claude-config").toUtf8());
        qputenv("FAIFOCODE_DAEMON_SOCKET", socketPath);
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", outside.filePath("local.token").toUtf8());
        const auto restore = qScopeGuard([&] {
            qunsetenv("CLAUDE_CONFIG_DIR");
            qunsetenv("FAIFOCODE_DAEMON_SOCKET");
            qunsetenv("FAIFOCODE_DAEMON_TOKEN_FILE");
            for (const auto& [variable, value] : saved)
                qputenv(variable.constData(), value);
        });

        EngineLog log;
        // Stands in for the Keychain, the one place that keeps the key.
        QByteArray vault;
        Anthropic anthropic;
        ClaudeCredentials credentials({[&](QString*) { return vault; },
                                       [&](const QByteArray& value, QString*) {
                                           vault = value;
                                           return true;
                                       },
                                       "test-memory"},
                                      nullptr, &anthropic);
        LocalJournal journal(state.filePath("journal.sqlite3"));
        CodexAdapter codex("/missing-provider");
        ClaudeAdapter claude(sidecar);
        claude.setCredentials(&credentials);
        SessionHost host(&journal, &codex, &claude);
        const auto stop = qScopeGuard([&] { claude.stop(); });
        LocalIpcServer server(&host, QString::fromUtf8(socketPath), token);
        server.setClaudeCredentials(&credentials);
        QVERIFY(server.listen());

        // Settings saves the key and checks the connection.
        faifocode::remote::DaemonClient client;
        const auto call = [&](const QString& operation, const QJsonObject& payload) {
            bool finished = false;
            QString error;
            client.call("provider.claude.credentials." + operation, payload, {}, 0,
                        [&](const QJsonObject& response, const QString& message) {
                            scan.bytes("ipc:" + operation,
                                       QJsonDocument(response).toJson() + message.toUtf8());
                            error = message;
                            finished = true;
                        });
            return QTest::qWaitFor([&] { return finished; }, 5000) ? error
                                                                   : QStringLiteral("no answer");
        };
        QCOMPARE(call("save", {{"enabled", true}, {"key", key}, {"budget_usd", 1}}), QString());
        QVERIFY(vault.contains(secret.toUtf8()));
        QCOMPARE(call("check", {}), QStringLiteral("Anthropic rejected this API key."));
        QCOMPARE(anthropic.requests, 1);

        // Two turns from the desktop, one per way the SDK reports a refusal.
        const auto turn = [](const QString& prompt) {
            return QJsonObject{
                {"prompt", prompt},
                {"options", QJsonObject{{"provider", "claude"}, {"model", "sonnet"}}}};
        };
        QString phoneSession;
        int expected = 0;
        for (const QString mode : {QString("mode:throw"), QString("mode:result")}) {
            QJsonObject payload = turn(mode);
            payload.insert("worktree_path", outside.path());
            const auto started = host.handleCommand({{"message_id", mode},
                                                     {"message_type", "session.start_turn"},
                                                     {"payload", payload}},
                                                    "desktop-test");
            QVERIFY(started.value("ok").toBool());
            phoneSession = started.value("session_id").toString();
            ++expected;
            QTRY_COMPARE_WITH_TIMEOUT(completedTurns(journal), expected, 15000);
        }

        // A third turn from the phone, through the relay.
        r03::Transport relay;
        relay.status = 202;
        relay.statusForPath.insert(heartbeatPath, 202);
        relay.responseForPath.insert(heartbeatPath, R"({"ok":true})");
        relay.statusForPath.insert(ackPath, 200);
        relay.responseForPath.insert(ackPath, R"({"status":"completed"})");
        CloudControlClient cloud(&journal, &host);
        Access::configure(cloud, relay);
        Access::machineKeyVersion(cloud, 1);
        Access::pathSalt(cloud, QByteArray(32, 's'));
        auto& crypto = Access::crypto(cloud);
        const auto keys = crypto.publicKeys();
        Access::pinDevice(cloud, "phone", 1, keys);
        relay.statusForPath.insert("/v2/device-keys/phone/1", 200);
        relay.responseForPath.insert(
            "/v2/device-keys/phone/1",
            QJsonDocument(QJsonObject{{"keys", keys}}).toJson(QJsonDocument::Compact));
        const auto sessions = journal.sessions();
        const auto target =
            std::find_if(sessions.cbegin(), sessions.cend(),
                         [&](const StoredSession& s) { return s.id == phoneSession; });
        QVERIFY(target != sessions.cend());
        QJsonObject command{
            {"id", commandId},
            {"kind", "session.start_turn"},
            {"attempt", 1},
            {"claimToken", "synthetic-claim"},
            {"workspaceId", "workspace-synthetic"},
            {"machineId", "machine-synthetic"},
            {"sessionId", target->id},
            {"sessionGeneration", target->generation},
            {"content",
             QJsonObject{
                 {"keyId", QStringLiteral("%1:%2:1").arg(target->id).arg(target->generation)},
                 {"keyEpoch", 1},
                 {"senderDeviceId", "phone"},
                 {"senderKeyVersion", 1}}}};
        const auto sealed = crypto.encrypt(
            QJsonDocument(turn("mode:throw")).toJson(QJsonDocument::Compact),
            Access::commandAad(cloud, command), target->id, target->generation, 1, "phone", 1);
        QVERIFY(!sealed.isEmpty());
        command.insert("content", sealed);
        Access::validCredential(cloud);
        Access::execute(cloud, command);
        const auto sent = [&](const QString& path) {
            QList<QByteArray> bodies;
            for (qsizetype i = 0; i < relay.requests.size(); ++i)
                if (relay.requests.at(i).url().path() == path)
                    bodies.append(relay.bodies.at(i));
            return bodies;
        };
        ++expected;
        QTRY_COMPARE_WITH_TIMEOUT(completedTurns(journal), expected, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(!sent(ackPath).isEmpty(), 5000);

        // Upload every journaled event, then publish the heartbeat.
        QSet<QString> uploaded;
        QSet<QString> journaled;
        // Accepted events leave the journal, so read it and the state directory before uploading.
        QByteArray turnErrors;
        scan.directory("before-upload", state.path());
        for (const auto& session : journal.sessions()) {
            const auto events = journal.eventsAfter(session.id, session.generation, 0);
            turnErrors.append(QJsonDocument(events).toJson());
            for (const auto value : events)
                journaled.insert(session.id + '#' +
                                 QString::number(value.toObject().value("cursor").toInteger()));
            relay.queuedForPath[eventsPath].clear();
            relay.responseForPath.insert(
                eventsPath,
                QJsonDocument(
                    QJsonObject{
                        {"acceptedThrough",
                         QJsonArray{QJsonObject{
                             {"sessionId", session.id},
                             {"sessionGeneration", session.generation},
                             {"cursor", events.last().toObject().value("cursor").toInteger()}}}}})
                    .toJson(QJsonDocument::Compact));
            Access::upload(cloud, session.id, session.generation);
            QTRY_VERIFY_WITH_TIMEOUT(Access::idle(cloud), 5000);
        }
        Access::publishHeartbeat(cloud);
        QTRY_VERIFY_WITH_TIMEOUT(!sent(heartbeatPath).isEmpty() && Access::heartbeatIdle(cloud),
                                 10000);

        // The relay sees sealed content, so open what it was sent before searching it.
        const QByteArray signingKey =
            CloudCrypto::fromBase64Url(keys.value("signingPublicKey").toString());
        QByteArray events, metadata, acknowledgement;
        for (const QByteArray& body : sent(eventsPath)) {
            for (const auto value :
                 QJsonDocument::fromJson(body).object().value("events").toArray()) {
                const auto envelope = value.toObject();
                const auto content = envelope.value("content").toObject();
                const QJsonObject raw{{"session_id", envelope.value("sessionId")},
                                      {"session_generation", envelope.value("sessionGeneration")},
                                      {"cursor", envelope.value("cursor")},
                                      {"turn_sequence", envelope.value("turnSequence")},
                                      {"event_type", envelope.value("eventType")}};
                QString error;
                const auto plain =
                    crypto.decrypt(content, Access::aad(cloud, raw, content), signingKey,
                                   envelope.value("sessionId").toString(),
                                   envelope.value("sessionGeneration").toInteger(), &error);
                QVERIFY2(!plain.isEmpty(), qPrintable(error));
                events.append(plain);
                uploaded.insert(envelope.value("sessionId").toString() + '#' +
                                QString::number(envelope.value("cursor").toInteger()));
            }
        }
        QCOMPARE(uploaded, journaled);
        int sealedMetadata = 0;
        std::function<void(const QJsonValue&, const QJsonObject&)> openMetadata =
            [&](const QJsonValue& value, const QJsonObject& owner) {
                if (value.isArray()) {
                    for (const auto item : value.toArray())
                        openMetadata(item, owner);
                    return;
                }
                const auto object = value.toObject();
                const auto content = object.value("content").toObject();
                if (object.contains("turnSequence") && !content.isEmpty()) {
                    const QString id = owner.value("id").toString();
                    const qint64 generation = owner.value("generation").toInteger();
                    const auto aad = CloudCrypto::canonical(
                        {QStringLiteral("ketplus"), 2, QStringLiteral("session-metadata"),
                         QStringLiteral("workspace-synthetic"), QStringLiteral("machine-synthetic"),
                         id, generation, object.value("cursor").toInteger(),
                         object.value("turnSequence").toInteger(),
                         content.value("keyId").toString(), 1, QStringLiteral("machine-synthetic"),
                         1});
                    const auto plain = crypto.decrypt(content, aad, signingKey, id, generation);
                    if (!plain.isEmpty()) {
                        metadata.append(plain);
                        ++sealedMetadata;
                    }
                    return;
                }
                for (auto it = object.begin(); it != object.end(); ++it)
                    openMetadata(it.value(), object.contains("id") ? object : owner);
            };
        for (const QByteArray& body : sent(heartbeatPath))
            openMetadata(QJsonDocument::fromJson(body).object(), {});
        QVERIFY(sealedMetadata > 0);
        for (const QByteArray& body : sent(ackPath)) {
            const auto response = QJsonDocument::fromJson(body).object();
            const auto content = response.value("encryptedResult").toObject();
            const auto plain = crypto.decrypt(
                content,
                Access::resultAad(cloud, command, 1, response.value("status").toString(),
                                  response.value("resultCode").toString(), content),
                signingKey, target->id, target->generation);
            QVERIFY(!plain.isEmpty());
            acknowledgement.append(plain);
        }
        QVERIFY(!acknowledgement.isEmpty());

        // Everything the engine holds or sent.
        scan.bytes("journal:events", turnErrors);
        scan.directory("state", state.path());
        log.restore();
        scan.bytes("log", log.text());
        scan.bytes("relay:events", events);
        scan.bytes("relay:metadata", metadata);
        scan.bytes("relay:result", acknowledgement);
        for (qsizetype i = 0; i < relay.requests.size(); ++i) {
            const auto& request = relay.requests.at(i);
            QByteArray wire = request.url().toEncoded() + '\n' + relay.bodies.at(i);
            for (const QByteArray& header : request.rawHeaderList())
                wire += '\n' + header + ": " + request.rawHeader(header);
            scan.bytes("relay:wire " + request.url().path(), wire);
        }
        for (auto it = r03::credentials.cbegin(); it != r03::credentials.cend(); ++it)
            scan.bytes("engine-secrets:" + it.key(), it.value());

        QVERIFY(scan.filesRead > 0);
        QVERIFY(scan.unreadable.isEmpty());
        QVERIFY(!log.text().isEmpty());
        // The refusal did reach the engine; only the key was taken out of it.
        QVERIFY(turnErrors.contains("invalid x-api-key"));
        QVERIFY(events.contains("invalid x-api-key"));
        if (redacting) {
            QVERIFY(turnErrors.contains("[redacted]"));
            QVERIFY2(scan.hits.isEmpty(), scan.report().constData());
        } else {
            // Without the sidecar's redaction the same scan finds the key where errors go.
            QVERIFY2(scan.found("journal:events"), scan.report().constData());
            QVERIFY2(scan.found("state:journal.sqlite3"), scan.report().constData());
            QVERIFY2(scan.found("relay:events"), scan.report().constData());
        }
    }
};
QTEST_GUILESS_MAIN(ClaudeKeyPrivacyTest)
#include "ClaudeKeyPrivacyTest.moc"
