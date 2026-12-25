// Which adapter names a heartbeat carries, depending on whether the latest answer listed
// `sessions.adapters/1`. A relay without it refuses a whole heartbeat naming one it does not know.
#include "CloudPrivacyTestAccess.h"
#include "FakeTransport.h"
#include "MemoryCredentials.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"

#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode::daemon;

namespace {
using Access = CloudPrivacyTestAccess;
const QString route = QStringLiteral("/v2/daemon/heartbeat");
const QStringList adapters{"codex", "claude", "cursor", "copilot", "antigravity", "grok"};

std::pair<int, QByteArray> answer(const bool everyAdapter, const QString& refused = {}) {
    QJsonArray rejected;
    if (!refused.isEmpty())
        rejected.append(
            QJsonObject{{"sessionId", refused}, {"code", "session_adapter_unsupported"}});
    QJsonObject body{{"ok", true}, {"accepted", true}, {"rejectedSessions", rejected}};
    if (everyAdapter)
        body.insert("compatibility",
                    QJsonObject{{"capabilities", QJsonArray{"sessions.adapters/1"}}});
    return {202, QJsonDocument(body).toJson(QJsonDocument::Compact)};
}

// Without the capability: Copilot and Grok Build stay here, Antigravity keeps the codex name.
const QMap<QString, QString> known{
    {"codex", "codex"}, {"claude", "claude"}, {"cursor", "cursor"}, {"antigravity", "codex"}};
const QMap<QString, QString> every{
    {"codex", "codex"},     {"claude", "claude"},           {"cursor", "cursor"},
    {"copilot", "copilot"}, {"antigravity", "antigravity"}, {"grok", "grok"}};

QMap<QString, QString> without(QMap<QString, QString> map, const QString& id) {
    map.remove(id);
    return map;
}
} // namespace

class SessionAdapterHeartbeatTest final : public QObject {
    Q_OBJECT
  private slots:
    void init() { r03::resetCredentials(); }

    void namesOnlyTheAdaptersTheLatestAnswerAllows() {
        QTemporaryDir directory;
        LocalJournal journal{directory.filePath("journal.sqlite")};
        CodexAdapter provider{directory.filePath("no-provider")};
        SessionHost host{&journal, &provider};
        r03::Transport transport;
        CloudControlClient client{&journal, &host};
        Access::configure(client, transport);
        Access::pathSalt(client, QByteArray(32, 's'));
        transport.statusForPath.insert(route, 202);
        for (const auto& adapter : adapters) {
            StoredSession session;
            session.id = adapter; // Named after its adapter, so a heartbeat reads as a map.
            session.worktreePath = directory.filePath(adapter);
            session.adapter = adapter;
            session.state = "ready";
            session.generation = 1;
            QVERIFY(journal.upsertSession(session));
        }
        // The capability list both ways.
        const auto publish = [&](const std::pair<int, QByteArray>& reply) {
            transport.queuedForPath[route].append(reply);
            const auto before = transport.requests.size();
            Access::publishHeartbeat(client);
            QMap<QString, QString> named;
            if (!QTest::qWaitFor(
                    [&] {
                        return transport.requests.size() > before && Access::heartbeatIdle(client);
                    },
                    5'000))
                return named;
            for (qsizetype i = before; i < transport.requests.size(); ++i) {
                if (transport.requests.at(i).url().path() != route)
                    continue;
                const auto body = QJsonDocument::fromJson(transport.bodies.at(i)).object();
                if (!body.value("capabilities").toArray().contains("sessions.adapters/1"))
                    return QMap<QString, QString>{};
                for (const auto& value : body.value("sessions").toArray()) {
                    const auto session = value.toObject();
                    named.insert(session.value("id").toString(),
                                 session.value("adapter").toString());
                }
            }
            return named;
        };

        QCOMPARE(publish(answer(false)), known); // The first heartbeat.
        QCOMPARE(publish(answer(false)), known); // An older relay.
        QCOMPARE(publish(answer(true)), known);  // The newer relay says so now.
        QCOMPARE(publish(answer(true, "grok")), every);
        // Refused alone: left out, with its events and keys, and not sent again.
        QCOMPARE(Access::refusedSessions(client), QSet<QString>{"grok"});
        QCOMPARE(publish(answer(true)), without(every, "grok"));
        QCOMPARE(publish(answer(true)), without(every, "grok"));
        QCOMPARE(Access::refusedSessions(client), QSet<QString>{"grok"});
        // The capability goes and comes back: the three names stop, then grok is offered again.
        QCOMPARE(publish(answer(false)), without(every, "grok"));
        QCOMPARE(publish(answer(true)), known);
        QCOMPARE(publish(answer(true, "grok")), every);
        // A refused heartbeat may mean a relay that was rolled back: start from what it knows.
        QCOMPARE(publish({503, "{}"}), without(every, "grok"));
        QCOMPARE(publish(answer(true)), known);
        QCOMPARE(publish(answer(true)), every);
        // Nothing was archived or deleted for having been left out.
        const auto stored = journal.sessions();
        QCOMPARE(stored.size(), adapters.size());
        for (const auto& session : stored)
            QVERIFY(session.archivedAt.isEmpty());
    }
};

QTEST_GUILESS_MAIN(SessionAdapterHeartbeatTest)
#include "SessionAdapterHeartbeatTest.moc"
