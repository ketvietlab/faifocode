// browser_tab.view/1 in the daemon: a stand-in browser worker and desktop on the real local
// socket, with scripted fake providers. No browser and no provider quota.
#include "browser/BrowserTabHost.h"
#include "BrowserToolLaunch.h"
#include "CodexBrowserTools.h"
#include "browser/BrowserTabLaunch.h"
#include "ipc/LocalIpcServer.h"

#include "AgentTestFixture.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QtEndian>
#include <QtTest>

#include <algorithm>
#include <memory>

#ifdef Q_OS_UNIX
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace faifocode::daemon;
using namespace agent_test;
namespace browser = faifocode::browser_tools;

namespace {

const QByteArray localToken(43, 'k');

QString endpoint() {
    const QString name = "fc-" + QUuid::createUuid().toString(QUuid::Id128).left(12);
#ifdef Q_OS_WIN
    return name;
#else
    return QDir::temp().filePath(name);
#endif
}

// A connection that keeps everything it is told, in order.
class Peer final {
  public:
    explicit Peer(const LocalIpcServer& server) {
        socket.connectToServer(server.fullServerName());
        connected = socket.waitForConnected(3000);
        QObject::connect(&socket, &QLocalSocket::readyRead, &socket, [this] { read(); });
    }

    // The answer's payload; a protocol failure comes back as {ok:false, error_code}.
    QJsonObject call(const QString& type, const QJsonObject& payload = {}) {
        const QString id = send(type, payload);
        (void)QTest::qWaitFor(
            [&] { return answers.contains(id) || socket.state() != QLocalSocket::ConnectedState; },
            5000);
        return answers.value(id);
    }
    QString send(const QString& type, const QJsonObject& payload = {}) {
        const QJsonObject message = request(type, payload);
        socket.write(protocol::encodeFrame(message));
        return message.value("message_id").toString();
    }
    QJsonObject hello(const QString& key, const QString& value) {
        return call("daemon.hello", {{key, value}, {"client_id", "desktop-" + key}});
    }
    bool owner() { return hello("token", QString::fromUtf8(localToken)).value("ok").toBool(); }

    QList<QJsonObject> events(const QString& type) const {
        QList<QJsonObject> found;
        for (const auto& message : messages)
            if (message.value("message_type") == type && !message.contains("correlation_id"))
                found.append(message.value("payload").toObject());
        return found;
    }
    // Waits for the `count`th event of a type and returns it.
    QJsonObject event(const QString& type, const int count = 1) const {
        (void)QTest::qWaitFor([&] { return events(type).size() >= count; }, 5000);
        const auto found = events(type);
        return found.size() >= count ? found.at(count - 1) : QJsonObject{};
    }
    // Everything the daemon sent before it answered this has arrived.
    void settle() { (void)call("daemon.clock"); }

    QLocalSocket socket;
    QList<QJsonObject> messages;
    QHash<QString, QJsonObject> answers;
    bool connected{false};
    // False: what arrives stays unread, until Qt's buffer and then the kernel's are full.
    bool reading{true};
    void resume() {
        reading = true;
        socket.setReadBufferSize(0);
        read();
    }

  private:
    void read() {
        if (!reading)
            return;
        buffer_ += socket.readAll();
        while (buffer_.size() >= 4) {
            const auto length = qsizetype(qFromBigEndian<quint32>(buffer_.constData()));
            if (buffer_.size() - 4 < length)
                break;
            const auto message = QJsonDocument::fromJson(buffer_.mid(4, length)).object();
            buffer_.remove(0, 4 + length);
            messages.append(message);
            if (message.contains("correlation_id"))
                answers.insert(message.value("correlation_id").toString(),
                               message.value("payload").toObject());
        }
    }

    QByteArray buffer_;
};

QJsonObject page(const QString& id, const QString& title = "Page", const QString& state = "open") {
    return {
        {"page_id", id}, {"title", title}, {"origin", "http://x"}, {"address", "http://x/" + id},
        {"width", 800},  {"height", 600},  {"state", state}};
}

QJsonObject report(const QJsonArray& pages, const QString& active = {},
                   const QJsonArray& closed = {}) {
    return {{"active_page_id", active}, {"pages", pages}, {"closed", closed}};
}

QJsonObject picture(const QString& pageId, const int number, const QString& data = "aGVsbG8=") {
    return {{"page_id", pageId}, {"frame", number},  {"width", 800},
            {"height", 600},     {"format", "jpeg"}, {"data", data}};
}

// A daemon with its socket and conversations of fake providers.
struct Daemon final {
    Fixture fixture;
    std::unique_ptr<LocalIpcServer> server;

    ~Daemon() { server.reset(); }

    bool open() {
        if (!fixture.open())
            return false;
        server = std::make_unique<LocalIpcServer>(fixture.host.get(), endpoint(), localToken);
        if (!server->listen())
            return false;
        fixture.host->setAgentEndpoint(server->fullServerName(), "/opt/faifoengine");
        return true;
    }
    browser_tab::Host& tabs() { return *fixture.host->browserTabs(); }
    QString conversation(const QString& provider = "claude", const QString& prompt = "hello") {
        const QString id = fixture.start(provider, prompt);
        (void)QTest::qWaitFor([&] { return fixture.count(id, "turn.completed") == 1; }, 10'000);
        return id;
    }
    // A greeted browser worker of the conversation.
    std::unique_ptr<Peer> worker(const QString& sessionId) {
        auto peer = std::make_unique<Peer>(*server);
        if (!peer->hello("browser_token", tabs().tokenFor(sessionId, 1)).value("ok").toBool())
            return nullptr;
        return peer;
    }
};

QByteArray journalBytes(const Fixture& fixture) {
    QByteArray all;
    for (const char* suffix : {"", "-wal"})
        all += logText(fixture.directory.filePath("journal.sqlite3") + suffix);
    return all;
}

QByteArray* capturedLog = nullptr;
void capture(QtMsgType, const QMessageLogContext&, const QString& message) {
    capturedLog->append(message.toUtf8() + '\n');
}

} // namespace

class BrowserTabHostTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void tokensGrantOnlyTheWorkersOwnMessages() {
        Daemon daemon;
        QVERIFY(daemon.open());
        const QString id = daemon.conversation();
        const QString token = daemon.tabs().tokenFor(id, 1);
        QCOMPARE(token.size(), 64);
        QVERIFY(token != daemon.fixture.host->agentToken(id));

        Peer worker(*daemon.server);
        const auto greeting = worker.hello("browser_token", token);
        QVERIFY(greeting.value("ok").toBool());
        QVERIFY(greeting.value("browser").toBool());
        QCOMPARE(greeting.value("protocol_version").toInt(), protocol::currentVersion);
        QVERIFY(!greeting.contains("features"));
        for (const QString type :
             {"session.list", "agents.whoami", "daemon.stop_if_idle", "pty.list",
              "browser_tab.subscribe", "browser_tab.watch", "browser_tab.next",
              "browser_tab.unwatch", "browser_tab.show_window", "browser_tab.worker.other"})
            QCOMPARE(worker.call(type).value("error_code").toString(), "forbidden");

        // Neither credential passes for the other.
        for (const auto& [key, value] :
             {std::pair{QString("agent_token"), token},
              std::pair{QString("browser_token"), daemon.fixture.host->agentToken(id)},
              std::pair{QString("browser_token"), QString("forged")},
              std::pair{QString("token"), token}}) {
            Peer refused(*daemon.server);
            QCOMPARE(refused.hello(key, value).value("error_code").toString(),
                     "authentication_failed");
        }

        Peer agent(*daemon.server);
        const auto agentGreeting = agent.hello("agent_token", daemon.fixture.host->agentToken(id));
        QVERIFY(agentGreeting.value("ok").toBool());
        QVERIFY(!agentGreeting.contains("features"));
        Peer owner(*daemon.server);
        const auto ownerGreeting =
            owner.call("daemon.hello", {{"token", QString::fromUtf8(localToken)},
                                        {"client_id", "desktop"},
                                        {"protocol_minor", protocol::currentMinor}});
        QVERIFY(ownerGreeting.value("features").toArray().contains(browser_tab::feature));
        QVERIFY(!ownerGreeting.value("capabilities").toArray().contains(browser_tab::feature));
        QVERIFY(!protocol::features(protocol::currentMinor).contains(browser_tab::feature));
        for (const QString type : {"browser_tab.subscribe", "browser_tab.watch", "browser_tab.next",
                                   "browser_tab.unwatch", "browser_tab.show_window"}) {
            QCOMPARE(agent.call(type).value("error_code").toString(), "forbidden");
            // Control v2 and peers reach SessionHost under their own client ids.
            QCOMPARE(daemon.fixture.host->handleCommand(request(type), "cloud-control-v2")
                         .value("error_code")
                         .toString(),
                     "forbidden");
        }
        for (const QString type : {"browser_tab.worker.state", "browser_tab.worker.activity",
                                   "browser_tab.worker.frame", "browser_tab.worker.show_window"}) {
            QCOMPARE(owner.call(type).value("error_code").toString(), "forbidden");
            QCOMPARE(agent.call(type).value("error_code").toString(), "forbidden");
        }

        // The token ends with its generation, and with its conversation.
        QVERIFY(daemon.tabs().isToken(token));
        const QString next = daemon.tabs().tokenFor(id, 2);
        QVERIFY(next != token);
        QVERIFY(!daemon.tabs().isToken(token));
        QVERIFY2(!daemon.tabs().isToken(next), "the conversation is not at that generation");
        const QString current = daemon.tabs().tokenFor(id, 1);
        auto second = daemon.worker(id);
        QVERIFY(second);
        daemon.tabs().forget(id);
        QVERIFY(!daemon.tabs().isToken(current));
        QTRY_COMPARE(second->socket.state(), QLocalSocket::UnconnectedState);
    }

    void onlyAnExplicitOwnerRequestRaisesTheNamedLiveWindow() {
        Daemon daemon;
        QVERIFY(daemon.open());
        const QString id = daemon.conversation();
        Peer desktop(*daemon.server);
        QVERIFY(desktop.owner());
        QVERIFY(desktop.call("browser_tab.subscribe").value("ok").toBool());
        auto worker = daemon.worker(id);
        QVERIFY(worker);

        auto fallback = report({});
        fallback.insert("window",
                        QJsonObject{{"mode", "headless"}, {"fallback_reason", "no-display"}});
        worker->send("browser_tab.worker.state", fallback);
        QCOMPARE(desktop.event("browser_tab.pages").value("window"), fallback.value("window"));
        QCOMPARE(desktop.call("browser_tab.subscribe").value("conversations").toArray().size(), 1);

        auto first = page("first");
        auto active = page("active");
        auto refused = page("refused", "Refused", "refused");
        first.insert("windowed", true);
        active.insert("windowed", true);
        refused.insert("windowed", true);
        auto state = report({first, active, refused, page("old-worker")}, "active");
        state.insert("window", QJsonObject{{"mode", "window"}});
        worker->send("browser_tab.worker.state", state);
        const auto updated = desktop.event("browser_tab.pages", 2);
        QVERIFY(updated.value("pages").toArray().first().toObject().value("windowed").toBool());
        auto target = [&](const char* pageId) {
            return QJsonObject{{"session_id", id}, {"page_id", QLatin1String(pageId)}};
        };
        QVERIFY(desktop.call("browser_tab.watch", target("active")).value("ok").toBool());
        for (const char* missing : {"unknown", "old-worker", "refused"})
            QCOMPARE(desktop.call("browser_tab.show_window", target(missing)).value("error_code"),
                     QJsonValue("not_found"));
        worker->settle();
        QVERIFY(worker->events("browser_tab.worker.show_window").isEmpty());

        QVERIFY(desktop.call("browser_tab.show_window", target("first")).value("ok").toBool());
        QCOMPARE(worker->event("browser_tab.worker.show_window"),
                 (QJsonObject{{"page_id", "first"}}));
        worker->send("browser_tab.worker.state", report({active}, "active"));
        QVERIFY(!desktop.event("browser_tab.pages", 3).isEmpty());
        QCOMPARE(desktop.call("browser_tab.show_window", target("first")).value("error_code"),
                 QJsonValue("not_found"));
        QCOMPARE(worker->events("browser_tab.worker.show_window").size(), 1);
    }

    void pagesAndWatchesPassBetweenWorkerAndDesktop() {
        Daemon daemon;
        QVERIFY(daemon.open());
        const QString id = daemon.conversation();
        Peer desktop(*daemon.server);
        QVERIFY(desktop.owner());
        const auto empty = desktop.call("browser_tab.subscribe");
        QVERIFY(empty.value("ok").toBool());
        QVERIFY(empty.value("conversations").isArray());
        QCOMPARE(empty.value("conversations").toArray().size(), 0);

        auto worker = daemon.worker(id);
        QVERIFY(worker);
        const QString title = QString("a\nb") + QChar(0x202e) + QChar(0x2066) + QChar(0x061c) +
                              QChar(0x200e) + QChar(0x200f) + "c" + QString(400, 'x');
        worker->send("browser_tab.worker.state",
                     report({page("p1", title), page("p2", "Second", "refused")}, "p1"));
        auto pages = desktop.event("browser_tab.pages");
        QCOMPARE(pages.value("session_id").toString(), id);
        QCOMPARE(pages.value("active_page_id").toString(), "p1");
        QCOMPARE(pages.value("pages").toArray().size(), 2);
        QCOMPARE(pages.value("pages").toArray().at(0).toObject().value("title").toString(),
                 "abc" + QString(Host::maximumTitleCharacters - 3, 'x'));
        const auto listed = desktop.call("browser_tab.subscribe").value("conversations").toArray();
        QCOMPARE(listed.size(), 1);
        QCOMPARE(listed.at(0).toObject(), pages);

        QCOMPARE(desktop.call("browser_tab.watch", {{"session_id", id}, {"page_id", "none"}})
                     .value("error_code")
                     .toString(),
                 "not_found");
        const auto watched =
            desktop.call("browser_tab.watch", {{"session_id", id}, {"page_id", "p1"}});
        const QString watchId = watched.value("watch_id").toString();
        QVERIFY(!watchId.isEmpty());
        QCOMPARE(worker->event("browser_tab.worker.watch").value("page_id").toString(), "p1");

        worker->send("browser_tab.worker.frame", picture("p1", 1));
        const auto frame = desktop.event("browser_tab.frame");
        QCOMPARE(frame.value("watch_id").toString(), watchId);
        QCOMPARE(frame.value("frame").toInt(), 1);
        QCOMPARE(frame.value("data").toString(), "aGVsbG8=");
        QCOMPARE(frame.value("width").toInt(), 800);

        worker->send(
            "browser_tab.worker.activity",
            {{"page_id", "p1"}, {"action", "type"}, {"x", 4}, {"y", 5}, {"text", "secret"}});
        const auto activity = desktop.event("browser_tab.activity");
        QCOMPARE(
            activity,
            (QJsonObject{
                {"watch_id", watchId}, {"page_id", "p1"}, {"action", "type"}, {"x", 4}, {"y", 5}}));

        QVERIFY(desktop.call("browser_tab.next", {{"watch_id", watchId}, {"frame", 1}})
                    .value("ok")
                    .toBool());
        const auto next = worker->event("browser_tab.worker.next");
        QCOMPARE(next.value("frame").toInt(), 1);
        QCOMPARE(next.value("page_id").toString(), "p1");

        QVERIFY(desktop.call("browser_tab.unwatch", {{"watch_id", watchId}}).value("ok").toBool());
        QCOMPARE(worker->event("browser_tab.worker.unwatch").value("page_id").toString(), "p1");
        QCOMPARE(desktop.call("browser_tab.unwatch", {{"watch_id", watchId}})
                     .value("error_code")
                     .toString(),
                 "not_found");

        // A page that closes ends its watches with its reason.
        const QString again =
            desktop.call("browser_tab.watch", {{"session_id", id}, {"page_id", "p1"}})
                .value("watch_id")
                .toString();
        worker->send(
            "browser_tab.worker.state",
            report({page("p2")}, "p2", {QJsonObject{{"page_id", "p1"}, {"reason", "turn_ended"}}}));
        QCOMPARE(desktop.event("browser_tab.watch_ended"),
                 (QJsonObject{{"watch_id", again}, {"reason", "turn_ended"}}));

        // A desktop that goes leaves no watch behind.
        {
            Peer other(*daemon.server);
            QVERIFY(other.owner());
            QVERIFY(other.call("browser_tab.watch", {{"session_id", id}, {"page_id", "p2"}})
                        .contains("watch_id"));
            QVERIFY(!worker->event("browser_tab.worker.watch", 3).isEmpty());
            other.socket.abort();
        }
        QCOMPARE(worker->event("browser_tab.worker.unwatch", 2).value("page_id").toString(), "p2");

        // Counts are bounded: the newest pages are kept.
        QJsonArray many;
        for (int index = 0; index < 70; ++index)
            many.append(page("m" + QString::number(index)));
        const auto before = desktop.events("browser_tab.pages").size();
        worker->send("browser_tab.worker.state", report(many, "m69"));
        pages = desktop.event("browser_tab.pages", before + 1);
        QCOMPARE(pages.value("pages").toArray().size(), Host::maximumPages);
        QCOMPARE(pages.value("active_page_id").toString(), "m69");

        // The worker's end closes its pages, with a reason.
        const QString last =
            desktop.call("browser_tab.watch", {{"session_id", id}, {"page_id", "m69"}})
                .value("watch_id")
                .toString();
        const auto count = desktop.events("browser_tab.pages").size();
        worker->socket.abort();
        pages = desktop.event("browser_tab.pages", count + 1);
        QCOMPARE(pages.value("pages").toArray().size(), 0);
        QCOMPARE(pages.value("closed").toArray().size(), Host::maximumPages);
        QCOMPARE(pages.value("closed").toArray().at(0).toObject().value("reason").toString(),
                 "browser_exited");
        QCOMPARE(desktop.event("browser_tab.watch_ended", 2),
                 (QJsonObject{{"watch_id", last}, {"reason", "browser_exited"}}));
    }

    void aReplacedWorkerStopsItsScreencasts() {
        Daemon daemon;
        QVERIFY(daemon.open());
        const QString id = daemon.conversation();
        auto earlier = daemon.worker(id);
        QVERIFY(earlier);
        earlier->send("browser_tab.worker.state", report({page("p1")}, "p1"));
        earlier->settle();
        Peer first(*daemon.server);
        Peer second(*daemon.server);
        QVERIFY(first.owner() && second.owner());
        for (Peer* desktop : {&first, &second})
            QVERIFY(desktop->call("browser_tab.watch", {{"session_id", id}, {"page_id", "p1"}})
                        .contains("watch_id"));

        auto later = daemon.worker(id);
        QVERIFY(later);
        QCOMPARE(earlier->event("browser_tab.worker.unwatch").value("page_id").toString(), "p1");
        for (Peer* desktop : {&first, &second})
            QCOMPARE(desktop->event("browser_tab.watch_ended").value("reason").toString(),
                     "browser_exited");
        earlier->settle();
        QCOMPARE(earlier->events("browser_tab.worker.unwatch").size(), 1); // Once for each page.
        later->settle();
        QCOMPARE(later->events("browser_tab.worker.unwatch").size(), 0);
    }

    void aWorkerThatDropsDuringStopDoesNotHideTheOthers() {
        Host tabs([](const QString&, qint64) { return true; });
        const QString token = tabs.tokenFor("session", 1);
        QList<quint64> told;
        // A send to a full socket aborts it, which reaches the host before the send returns.
        connect(&tabs, &Host::outgoing, &tabs,
                [&](const quint64 connection, const QString& type, const QJsonObject&) {
                    if (type != "browser_tab.worker.turn")
                        return;
                    told.append(connection);
                    tabs.connectionClosed(connection);
                });
        QList<quint64> connections;
        for (quint64 connection = 1; connection <= 40; ++connection) {
            tabs.workerConnected(connection, token);
            connections.append(connection);
        }
        tabs.turnStopped("session");
        std::sort(told.begin(), told.end());
        QCOMPARE(told, connections);
    }

    void eachWatcherGetsNewerPicturesAtItsOwnPace() {
        Daemon daemon;
        QVERIFY(daemon.open());
        const QString id = daemon.conversation();
        auto worker = daemon.worker(id);
        QVERIFY(worker);
        worker->send("browser_tab.worker.state", report({page("p1")}, "p1"));
        worker->settle();
        Peer fast(*daemon.server);
        Peer slow(*daemon.server);
        Peer third(*daemon.server);
        QVERIFY(fast.owner() && slow.owner() && third.owner());
        const QJsonObject target{{"session_id", id}, {"page_id", "p1"}};
        const QString a = fast.call("browser_tab.watch", target).value("watch_id").toString();
        const QString b = slow.call("browser_tab.watch", target).value("watch_id").toString();
        QVERIFY(!a.isEmpty() && !b.isEmpty());
        QCOMPARE(third.call("browser_tab.watch", target).value("error_code").toString(),
                 "limit_reached");

        for (int number = 1; number <= 3; ++number) {
            worker->send("browser_tab.worker.frame", picture("p1", number));
            QCOMPARE(fast.event("browser_tab.frame", number).value("frame").toInt(), number);
            fast.call("browser_tab.next", {{"watch_id", a}, {"frame", number}});
            QCOMPARE(worker->event("browser_tab.worker.next", number).value("frame").toInt(),
                     number);
        }
        slow.settle();
        QCOMPARE(slow.events("browser_tab.frame").size(), 1);
        slow.call("browser_tab.next", {{"watch_id", b}, {"frame", 1}});
        QCOMPARE(slow.event("browser_tab.frame", 2).value("frame").toInt(), 3);
        worker->settle();
        QCOMPARE(worker->events("browser_tab.worker.watch").size(), 1);
        QCOMPARE(worker->events("browser_tab.worker.next").size(), 3);

        fast.call("browser_tab.unwatch", {{"watch_id", a}});
        worker->settle();
        QCOMPARE(worker->events("browser_tab.worker.unwatch").size(), 0);
        slow.call("browser_tab.unwatch", {{"watch_id", b}});
        QVERIFY(!worker->event("browser_tab.worker.unwatch").isEmpty());
        // Nothing is kept once the last watch ends.
        const QString c = third.call("browser_tab.watch", target).value("watch_id").toString();
        third.settle();
        QCOMPARE(third.events("browser_tab.frame").size(), 0);
        QVERIFY(!c.isEmpty());
    }

    void aClientThatStopsAskingKeepsItsConnection() {
        Daemon daemon;
        QVERIFY(daemon.open());
        const QString id = daemon.conversation();
        auto worker = daemon.worker(id);
        QVERIFY(worker);
        worker->send("browser_tab.worker.state", report({page("p1"), page("p2")}, "p1"));
        worker->settle();
        Peer desktop(*daemon.server);
        QVERIFY(desktop.owner());
        for (const QString name : {"p1", "p2"})
            QVERIFY(desktop.call("browser_tab.watch", {{"session_id", id}, {"page_id", name}})
                        .contains("watch_id"));
        // It stops reading as well, while pictures of the largest size keep coming.
        desktop.reading = false;
        desktop.socket.setReadBufferSize(1024);
        const QString data(600 * 1024, 'A');
        for (int number = 1; number <= 12; ++number)
            for (const QString name : {"p1", "p2"}) {
                worker->send("browser_tab.worker.frame", picture(name, number, data));
                worker->settle();
            }
        QCOMPARE(desktop.socket.state(), QLocalSocket::ConnectedState);
        // No older pictures wait in the daemon: at most the one of each watch is still unsent.
        for (const auto* accepted : daemon.server->findChildren<QLocalSocket*>())
            QVERIFY(accepted->bytesToWrite() <= 2 * (data.size() + 4096));
        desktop.resume();
        const QString clock = desktop.send("daemon.clock");
        const QString session = daemon.conversation("claude", "meanwhile");
        QVERIFY(!session.isEmpty());
        QTRY_VERIFY(desktop.answers.contains(clock));
        QTRY_VERIFY(!desktop.events("session.event").isEmpty());
        desktop.settle();
        // One picture for each watch, and no more until it asks.
        QCOMPARE(desktop.events("browser_tab.frame").size(), 2);
    }

    void onlyAConnectionThatWatchesGetsAWiderSendBuffer() {
#ifndef Q_OS_UNIX
        QSKIP("A Windows pipe keeps its buffer.");
#else
        Daemon daemon;
        QVERIFY(daemon.open());
        const QString id = daemon.conversation();
        auto worker = daemon.worker(id);
        QVERIFY(worker);
        worker->send("browser_tab.worker.state", report({page("p1")}, "p1"));
        worker->settle();
        Peer watching(*daemon.server);
        Peer other(*daemon.server);
        QVERIFY(watching.owner() && other.owner());
        const auto sendBuffer = [](const int descriptor) {
            int bytes = -1;
            socklen_t length = sizeof bytes;
            (void)::getsockopt(descriptor, SOL_SOCKET, SO_SNDBUF, &bytes, &length);
            return bytes;
        };
        // What this system gives a local socket that asks: it may give less, or refuse.
        int probe[2];
        QCOMPARE(::socketpair(AF_UNIX, SOCK_STREAM, 0, probe), 0);
        const int fresh = sendBuffer(probe[0]);
        const int asked = 256 * 1024;
        (void)::setsockopt(probe[0], SOL_SOCKET, SO_SNDBUF, &asked, sizeof asked);
        const int granted = sendBuffer(probe[0]);
        ::close(probe[0]);
        ::close(probe[1]);
        const auto buffers = [&] {
            QHash<const QLocalSocket*, int> found;
            for (const auto* accepted : daemon.server->findChildren<QLocalSocket*>())
                found.insert(accepted, sendBuffer(static_cast<int>(accepted->socketDescriptor())));
            return found;
        };
        const auto before = buffers();
        QVERIFY(watching.call("browser_tab.watch", {{"session_id", id}, {"page_id", "p1"}})
                    .contains("watch_id"));
        const auto after = buffers();
        QCOMPARE(after.size(), before.size());
        int changed = 0;
        for (auto it = after.cbegin(); it != after.cend(); ++it) {
            QVERIFY(before.contains(it.key()));
            if (it.value() == before.value(it.key()))
                continue;
            QCOMPARE(it.value(), granted);
            ++changed;
        }
        QCOMPARE(changed, granted == fresh ? 0 : 1);
#endif
    }

    void titlesAddressesAndPicturesAreNeverRecorded() {
        QByteArray log;
        capturedLog = &log;
        const auto previous = qInstallMessageHandler(capture);
        const auto restore = qScopeGuard([previous] { qInstallMessageHandler(previous); });
        Daemon daemon;
        QVERIFY(daemon.open());
        const QString id = daemon.conversation();
        const QString marker = "MARKER7f3a9c";
        Peer desktop(*daemon.server);
        QVERIFY(desktop.owner());
        desktop.call("browser_tab.subscribe");
        auto worker = daemon.worker(id);
        QVERIFY(worker);
        QJsonObject marked = page("p1", marker);
        marked.insert("origin", "http://" + marker);
        marked.insert("address", "http://x/" + marker);
        worker->send("browser_tab.worker.state", report({marked}, "p1"));
        worker->settle();
        QVERIFY(desktop.call("browser_tab.watch", {{"session_id", id}, {"page_id", "p1"}})
                    .contains("watch_id"));
        worker->send("browser_tab.worker.frame", picture("p1", 1, marker));
        QVERIFY(!desktop.event("browser_tab.frame").isEmpty());
        // Errors, and a message over the frame limit.
        desktop.call("browser_tab.watch", {{"session_id", marker}, {"page_id", marker}});
        worker->call("browser_tab.watch", {{"title", marker}});
        worker->socket.write(protocol::encodeFrame(request(
            "browser_tab.worker.frame", picture("p1", 2, marker + QString(1'100'000, 'A')))));
        QTRY_COMPARE(worker->socket.state(), QLocalSocket::UnconnectedState);
        // The conversation goes on being journaled after all of it.
        QVERIFY(!daemon.conversation("claude", "after").isEmpty());
        QVERIFY(journalBytes(daemon.fixture).contains("after"));
        QVERIFY(!journalBytes(daemon.fixture).contains(marker.toUtf8()));
        QVERIFY(!log.contains(marker.toUtf8()));
    }

    void everyStopReachesTheWorkerAndTheNextTurnLiftsIt_data() {
        QTest::addColumn<QString>("provider");
        QTest::addColumn<QString>("prompt");
        QTest::newRow("claude") << "claude" << "please hang";
        QTest::newRow("acp") << "cursor" << "hang";
        QTest::newRow("codex") << "codex" << "hang-until-stopped";
    }

    void everyStopReachesTheWorkerAndTheNextTurnLiftsIt() {
        QFETCH(QString, provider);
        QFETCH(QString, prompt);
        Daemon daemon;
        QVERIFY(daemon.open());
        const QString log = provider == "claude"   ? daemon.fixture.claudeLog
                            : provider == "cursor" ? daemon.fixture.cursorLog
                                                   : daemon.fixture.codexLog;
        const QByteArray turnLine = provider == "codex"    ? "turn-start:"
                                    : provider == "cursor" ? "\nprompt:"
                                                           : "turn:";
        const auto turnsAtProvider = [&] { return logText(log).count(turnLine); };

        const QString id = daemon.conversation(provider, "hello");
        auto worker = daemon.worker(id);
        QVERIFY(worker);
        // The changes of state. A stop of a turn that is still starting is made again when the
        // provider has it, so `stopped` may repeat.
        const auto states = [&] {
            QStringList seen;
            for (const auto& turn : worker->events("browser_tab.worker.turn"))
                if (seen.isEmpty() || seen.last() != turn.value("state").toString())
                    seen.append(turn.value("state").toString());
            return seen;
        };
        qsizetype atRunning = -1;
        connect(&daemon.tabs(), &browser_tab::Host::outgoing, this,
                [&](quint64, const QString& type, const QJsonObject& payload) {
                    if (type == "browser_tab.worker.turn" && payload.value("state") == "running")
                        atRunning = turnsAtProvider();
                });
        const auto interrupt = [&] {
            return daemon.fixture.host->handleCommand(request("session.interrupt", {}, id, 1),
                                                      "desktop-test");
        };

        const auto before = turnsAtProvider();
        QCOMPARE(daemon.fixture.start(provider, prompt, id), id);
        QTRY_COMPARE_WITH_TIMEOUT(turnsAtProvider(), before + 1, 10'000);
        QCOMPARE(states(), QStringList{});
        QVERIFY(interrupt().value("ok").toBool());
        QTRY_COMPARE(states(), QStringList{"stopped"});
        QTRY_COMPARE_WITH_TIMEOUT(daemon.fixture.count(id, "turn.completed"), 2, 10'000);

        // A worker that connects while the turn is stopped hears of it.
        worker = daemon.worker(id);
        QVERIFY(worker);
        QTRY_COMPARE(states(), QStringList{"stopped"});

        const auto stopped = turnsAtProvider();
        QCOMPARE(daemon.fixture.start(provider, "again", id), id);
        QTRY_COMPARE_WITH_TIMEOUT(daemon.fixture.count(id, "turn.completed"), 3, 10'000);
        QTRY_COMPARE(states(), (QStringList{"stopped", "running"}));
        QCOMPARE(atRunning, stopped); // Before the provider had the turn.

        // Stop while the turn is still starting.
        QCOMPARE(daemon.fixture.start(provider, prompt, id), id);
        QVERIFY(interrupt().value("ok").toBool());
        QTRY_COMPARE(states(), (QStringList{"stopped", "running", "stopped"}));
        QTRY_COMPARE_WITH_TIMEOUT(daemon.fixture.count(id, "turn.completed"), 4, 10'000);
        QCOMPARE(states().last(), "stopped");
    }

    void everyProviderGetsItsConversationsOwnToken() {
        QTemporaryDir root;
        const auto write = [&](const QString& path) {
            QDir().mkpath(QFileInfo(path).absolutePath());
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write("x") == 1;
        };
        // A browser runtime that the launch resolves; nothing of it is ever run.
        const QString app = root.filePath("apps/browser");
        QVERIFY(write(app + "/src/mcp.mjs"));
        QVERIFY(QDir().mkpath(app + "/node_modules/@modelcontextprotocol/server"));
        QVERIFY(QDir().mkpath(app + "/node_modules/playwright-core"));
        const QString node = root.filePath(fixtureName("node"));
        QVERIFY(write(node));
        QVERIFY(QFile::setPermissions(node, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        const QByteArray previous = qgetenv("FAIFOCODE_BROWSER_TOOLS_CONFIG");
        qputenv("FAIFOCODE_BROWSER_TOOLS_CONFIG", QFile::encodeName(root.filePath("browser.json")));
        const auto restore =
            qScopeGuard([&] { qputenv("FAIFOCODE_BROWSER_TOOLS_CONFIG", previous); });
        browser::Settings settings;
        settings.browserAppPath = app;
        settings.nodePath = node;
        settings.allowedOrigins = "http://127.0.0.1:3456";
        settings.openChromeWindow = true;
        QVERIFY(browser::saveSettings(settings, browser::settingsFilePath()));

        Daemon daemon;
        QVERIFY(daemon.open());
        const QString socket = daemon.server->fullServerName();
        const auto lines = [](const QString& path, const QByteArray& prefix) {
            QList<QJsonObject> found;
            for (const QByteArray& line : logText(path).split('\n'))
                if (line.startsWith(prefix))
                    found.append(QJsonDocument::fromJson(line.mid(prefix.size())).object());
            return found;
        };
        const auto check = [&](const QJsonObject& env, const QString& id, const QString& provider) {
            QCOMPARE(env.value(browser_tab::socketVariable).toString(), socket);
            QCOMPARE(env.value(browser_tab::tokenVariable).toString(),
                     daemon.tabs().tokenFor(id, 1));
            QVERIFY(daemon.tabs().isToken(env.value(browser_tab::tokenVariable).toString()));
            QCOMPARE(env.value(browser_tab::providerVariable).toString(), provider);
        };

        const auto claude = [&] {
            const auto seen = lines(daemon.fixture.claudeLog, "browser:");
            return seen.isEmpty()
                       ? QJsonObject{}
                       : seen.last().value("faifocode_browser").toObject().value("env").toObject();
        };
        const auto acp = [&] {
            QJsonObject env;
            const auto seen = lines(daemon.fixture.cursorLog, "browser:");
            if (seen.isEmpty())
                return env;
            for (const auto& server : seen.last().value("mcpServers").toArray())
                if (server.toObject().value("name") == "faifocode_browser")
                    for (const auto& entry : server.toObject().value("env").toArray())
                        env.insert(entry.toObject().value("name").toString(),
                                   entry.toObject().value("value"));
            return env;
        };
        for (const QString provider : {"claude", "cursor"}) {
            const QString first = daemon.conversation(provider, "one");
            check(provider == "claude" ? claude() : acp(), first, provider);
            QCOMPARE(daemon.fixture.start(provider, "resumed", first), first);
            QTRY_COMPARE_WITH_TIMEOUT(daemon.fixture.count(first, "turn.completed"), 2, 10'000);
            check(provider == "claude" ? claude() : acp(), first, provider);
            const QString other = daemon.conversation(provider, "two");
            check(provider == "claude" ? claude() : acp(), other, provider);
            QCOMPARE((provider == "claude" ? claude() : acp()).value("FAIFOCODE_BROWSER_WINDOW"),
                     QJsonValue("1"));
            QVERIFY(daemon.tabs().tokenFor(first, 1) != daemon.tabs().tokenFor(other, 1));
        }
        QVERIFY(!logText(daemon.fixture.claudeLog).contains(browser_tab::channelParameter));

        const auto codex = [&](const QByteArray& prefix, const QString& id) {
            const auto seen = lines(daemon.fixture.codexLog, prefix);
            QVERIFY(!seen.isEmpty());
            QVERIFY(!seen.last().contains(browser_tab::channelParameter));
            const QJsonObject config = seen.last().value("config").toObject();
            // One dotted key for each variable: an `env` object would replace the launch's own.
            QVERIFY(!config.contains("mcp_servers.faifocode_browser.env"));
            const QString prefixKey = "mcp_servers.faifocode_browser.env.";
            QJsonObject env;
            for (auto it = config.constBegin(); it != config.constEnd(); ++it)
                if (it.key().startsWith(prefixKey))
                    env.insert(it.key().mid(prefixKey.size()), it.value());
            QCOMPARE(env.size(), 3);
            check(env, id, QStringLiteral("codex"));
        };
        const QString thread = daemon.conversation("codex", "one");
        codex("setup:", thread);
        // The process itself still carries the origin policy.
        QVERIFY(logText(daemon.fixture.codexLog).contains("FAIFOCODE_BROWSER_ALLOWED_ORIGINS"));
        daemon.fixture.restart();
        daemon.server.reset();
        daemon.server =
            std::make_unique<LocalIpcServer>(daemon.fixture.host.get(), endpoint(), localToken);
        QVERIFY(daemon.server->listen());
        daemon.fixture.host->setAgentEndpoint(socket, "/opt/faifoengine");
        QCOMPARE(daemon.fixture.start("codex", "resumed", thread), thread);
        QTRY_COMPARE_WITH_TIMEOUT(daemon.fixture.count(thread, "turn.completed"), 2, 10'000);
        codex("setup:", thread);
        QString fork;
        daemon.fixture.host->forkSession(
            request("session.fork", {}, thread, 1), [&](const QJsonObject& result) {
                QVERIFY2(result.value("ok").toBool(), qPrintable(text(result)));
                fork = result.value("session_id").toString();
            });
        QTRY_VERIFY_WITH_TIMEOUT(!fork.isEmpty(), 10'000);
        codex("fork:", fork);
        QVERIFY(daemon.tabs().tokenFor(fork, 1) != daemon.tabs().tokenFor(thread, 1));
    }

    void withoutTheBrowserServerCodexGetsNoChannel() {
        QJsonObject params{{browser_tab::channelParameter, browser_tab::channel("s", "t", "codex")},
                           {"cwd", "/"}};
        browser_tab::applyCodexChannel(params, false);
        QCOMPARE(params, (QJsonObject{{"cwd", "/"}}));
    }

  private:
    using Host = browser_tab::Host;
};

QTEST_GUILESS_MAIN(BrowserTabHostTest)
#include "BrowserTabHostTest.moc"
