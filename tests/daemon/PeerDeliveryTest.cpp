// How one link is shared between its subscriptions: new events first, catching up in turns, a
// bounded tick, order per conversation, transfers on bulk beside live events, and the pacing of
// a link over the message socket (with a clock the test moves).
#include "PeerDeliveryFixture.h"
#include "transport/RelayPeerLink.h"
#include "transport/Signaling.h"
#include <QtTest>

using namespace faifocode::daemon::transport;
using namespace faifocode::daemon::transport::test;

namespace {
constexpr qsizetype rate = SendPacing::bytesPerSecond;
constexpr qsizetype burst = SendPacing::burstBytes;
constexpr qsizetype ceiling = SendPacing::ceilingPerSecond;

// A device on the message socket, admitted directly.
struct Socket {
    struct Sent {
        qint64 at;
        qsizetype bytes;
        QJsonObject frame;
    };
    Journal journal;
    RemotePeers peers{journal.reader()};
    QList<Sent> sent;
    Received received;
    bool refusing{false};
    qint64 time{1'000'000'000};
    RelayPeerLink* link{nullptr};
    Socket() {
        peers.setClock([this] { return time; });
        open();
    }
    void open() {
        link = new RelayPeerLink("device", [this](const QJsonObject& message) {
            if (refusing)
                return false;
            const auto frame = message.value("frame").toObject();
            sent.append(
                {time, QJsonDocument(message).toJson(QJsonDocument::Compact).size(), frame});
            received.take(frame);
            return true;
        });
        peers.acceptRelay("device", 1, link, 1);
    }
    void follow(const QStringList& names) {
        for (const auto& name : names)
            link->deliver(subscribe(name));
    }
    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            time += 50;
            peers.tick();
        }
    }
    // Every span of messages fits the burst and the refill since its first one.
    bool withinBudget() const {
        for (qsizetype first = 0; first < sent.size(); ++first) {
            qsizetype span = 0;
            for (auto i = first; i < sent.size(); ++i) {
                span += sent.at(i).bytes;
                if (span > burst + (sent.at(i).at - sent.at(first).at) * rate / 1000)
                    return false;
            }
        }
        return true;
    }
    // Every window of one second that starts at `from` or later stays under the ceiling.
    bool underCeiling(qint64 from) const {
        for (qsizetype first = 0; first < sent.size(); ++first) {
            const auto start = sent.at(first).at;
            qsizetype window = 0;
            for (auto i = first; i < sent.size() && sent.at(i).at < start + 1000; ++i)
                window += sent.at(i).bytes;
            if (window > (start >= from ? ceiling : burst + ceiling)) {
                qWarning() << window << "bytes in the second from" << start;
                return false;
            }
        }
        return true;
    }
    qsizetype bytes() const {
        qsizetype total = 0;
        for (const auto& message : sent)
            total += message.bytes;
        return total;
    }
};
} // namespace

class PeerDeliveryTest final : public QObject {
    Q_OBJECT
  private slots:
    void welcomeSaysManyConversationsCanBeFollowed_data() {
        QTest::addColumn<QJsonArray>("capabilities");
        QTest::addRow("reads") << QJsonArray{"session.read"};
        QTest::addRow("teams") << QJsonArray{"session.read", "teams.read", "teams.write"};
    }
    void welcomeSaysManyConversationsCanBeFollowed() {
        QFETCH(QJsonArray, capabilities);
        Journal journal;
        RemotePeers peers(journal.reader());
        auto* link = accept(peers, capabilities);
        QVERIFY(link);
        QCOMPARE(link->sent.size(), 1);
        const auto welcome = QJsonDocument::fromJson(link->sent.first().bytes).object();
        QCOMPARE(welcome.value("type").toString(), QStringLiteral("welcome"));
        QVERIFY(welcome.value("capabilities").toArray().contains("events.many_live/1"));
        QCOMPARE(welcome.value("capabilities").toArray().contains("teams.remote/1"),
                 capabilities.contains("teams.read"));
    }

    // The limit of a socket message counts the envelope: a message above it ends the link.
    void pagesAtTheMessageLimitStayWithinItWrapped() {
        const QString device(128, QLatin1Char('d'));
        const QString session(128, QLatin1Char('s'));
        QList<qsizetype> wrapped;
        QList<QString> types;
        Journal journal;
        RemotePeers peers(journal.reader());
        qint64 time = 1'000'000'000;
        peers.setClock([&] { return time; });
        auto* link = new RelayPeerLink(device, [&](const QJsonObject& message) {
            wrapped << QJsonDocument(message).toJson(QJsonDocument::Compact).size();
            types << message.value("frame").toObject().value("type").toString();
            return true;
        });
        QVERIFY(peers.acceptRelay(device, 1, link, std::numeric_limits<qint32>::max()));
        // An event's JSON is its content and about 25 bytes: these cross the page budget.
        for (qsizetype content = FrameCodec::messageLimit - 1100;
             content < FrameCodec::messageLimit - 1000; ++content)
            journal.add(session, 1, content);
        link->deliver(subscribe(session));
        for (int i = 0; i < 200 && !types.contains("gap"); ++i) {
            time += 1000;
            peers.tick();
        }
        QVERIFY(types.size() > 1);
        QCOMPARE(types.first(), QStringLiteral("events"));
        QCOMPARE(types.last(), QStringLiteral("gap"));
        for (const auto size : std::as_const(wrapped))
            QVERIFY(size <= FrameCodec::messageLimit);
        QVERIFY(*std::max_element(wrapped.cbegin(), wrapped.cend()) >
                FrameCodec::messageLimit - 1024);
        QCOMPARE(peers.size(), 1);
    }

    void newEventsOfSixteenConversationsGoWithinTwoTicks_data() {
        QTest::addColumn<qsizetype>("size");
        for (const qsizetype kib : {4, 40, 62})
            QTest::addRow("%dKiB", int(kib)) << kib * 1024;
    }
    void newEventsOfSixteenConversationsGoWithinTwoTicks() {
        QFETCH(qsizetype, size);
        Journal journal;
        RemotePeers peers(journal.reader());
        auto* link = accept(peers);
        QVERIFY(link);
        const auto names = sessions(16);
        for (const auto& name : names) {
            journal.add(name, 3);
            link->frame(subscribe(name));
        }
        peers.tick();
        for (const auto& name : names) {
            QVERIFY(link->received.complete(name, 3));
            journal.add(name, 1, size);
            peers.eventsChanged(name);
        }
        peers.tick();
        peers.tick();
        for (const auto& name : names)
            QVERIFY(link->received.complete(name, 4));
    }

    void aConversationWithNothingNewIsNotRead() {
        Journal journal;
        RemotePeers peers(journal.reader());
        auto* link = accept(peers);
        QVERIFY(link);
        for (const auto& name : sessions(16)) {
            journal.add(name, 1);
            link->frame(subscribe(name));
        }
        peers.tick();
        journal.reads.clear();
        for (int i = 0; i < 20; ++i)
            peers.tick();
        QCOMPARE(journal.totalReads(), 0);
        journal.add("s7", 1);
        peers.eventsChanged("s7");
        peers.tick();
        QCOMPARE(journal.totalReads(), 1);
        QCOMPARE(journal.reads.value("s7"), 1);
    }

    void catchingUpTakesTurnsAndNewEventsStayAhead() {
        Journal journal;
        RemotePeers peers(journal.reader());
        auto* link = accept(peers);
        QVERIFY(link);
        const auto live = sessions(8, "live");
        const auto behind = sessions(8, "behind");
        for (const auto& name : live) {
            journal.add(name, 1);
            link->frame(subscribe(name));
        }
        peers.tick();
        for (const auto& name : behind) {
            journal.add(name, 1500, 2 * 1024);
            link->frame(subscribe(name));
        }
        for (int round = 0; round < 10; ++round) {
            for (const auto& name : live) {
                journal.add(name, 1);
                peers.eventsChanged(name);
            }
            const auto before = link->bytes;
            journal.reads.clear();
            peers.tick();
            // One tick reads and sends a bounded amount.
            QVERIFY(link->bytes - before <= 256 * 1024 + FrameCodec::messageLimit);
            QVERIFY(journal.totalReads() <= 33);
            peers.tick();
            for (const auto& name : live)
                QVERIFY(link->received.complete(name, round + 2));
            int least = INT_MAX, most = 0;
            for (const auto& name : behind) {
                least = std::min(least, link->received.pages.value(name));
                most = std::max(most, link->received.pages.value(name));
            }
            QVERIFY(least > 0);
            QVERIFY2(most - least <= 1, qPrintable(QString("%1..%2").arg(least).arg(most)));
        }
        for (int i = 0; i < 2000; ++i)
            peers.tick();
        for (const auto& name : behind)
            QVERIFY(link->received.complete(name, 1500));
    }

    void aSlowLinkKeepsTheJournalOnDisk() {
        Journal journal;
        RemotePeers peers(journal.reader());
        auto* link = accept(peers);
        QVERIFY(link);
        for (const auto& name : sessions(16)) {
            journal.add(name, 500, 2 * 1024);
            link->frame(subscribe(name));
        }
        link->blocked = true;
        for (int i = 0; i < 50; ++i)
            peers.tick();
        QCOMPARE(journal.totalReads(), 1); // the one page the queue holds
        QCOMPARE(peers.size(), 1);
        link->blocked = false;
        for (int i = 0; i < 1000; ++i)
            peers.tick();
        for (const auto& name : sessions(16))
            QVERIFY(link->received.complete(name, 500));
    }

    void aResetOfOneConversationLeavesTheOthers() {
        Journal journal;
        RemotePeers peers(journal.reader());
        auto* link = accept(peers);
        QVERIFY(link);
        for (const auto& name : sessions(4)) {
            journal.add(name, 300, 1024);
            link->frame(subscribe(name));
        }
        peers.tick();
        journal.reset.insert("s1");
        for (int i = 0; i < 100; ++i)
            peers.tick();
        int resets = 0;
        for (const auto& packet : std::as_const(link->sent)) {
            const auto frame = QJsonDocument::fromJson(packet.bytes).object();
            if (frame.value("type") == "session.reset") {
                ++resets;
                QCOMPARE(frame.value("sessionId").toString(), QStringLiteral("s1"));
            }
        }
        QCOMPARE(resets, 1);
        for (const auto* name : {"s0", "s2", "s3"})
            QVERIFY(link->received.complete(name, 300));
    }

    void newEventsPassAHistoryPageStillOnBulk() {
        Journal journal;
        RemotePeers peers(journal.reader());
        auto* link = accept(peers);
        QVERIFY(link);
        journal.add("s", 1);
        link->frame(subscribe("s"));
        peers.tick();
        link->bulkBlocked = true;
        const QJsonObject history{{"type", "command.result"},
                                  {"result", QString(3 * 1024 * 1024, QLatin1Char('h'))}};
        QVERIFY(peers.send("one", history));
        for (int i = 2; i <= 4; ++i) {
            journal.add("s", 1);
            peers.eventsChanged("s");
            peers.tick();
            QVERIFY(link->received.complete("s", i));
        }
        link->bulkBlocked = false;
        peers.tick();
        FrameCodec codec;
        QString error;
        QJsonObject page;
        for (const auto& packet : std::as_const(link->sent))
            if (packet.binary) {
                page = codec.receive(packet, 1, &error);
                QVERIFY2(error.isEmpty(), qPrintable(error));
            }
        QCOMPARE(page.value("result"), history.value("result"));
        QCOMPARE(peers.size(), 1);
    }

    // An event above one message goes as a transfer, and nothing of its conversation passes it.
    void anEventAboveOneMessageIsNotOvertaken() {
        Journal journal;
        RemotePeers peers(journal.reader());
        auto* link = accept(peers);
        QVERIFY(link);
        journal.add("big", 1, 400 * 1024);
        journal.add("big", 1);
        journal.add("other", 1);
        link->bulkBlocked = true;
        link->frame(subscribe("big"));
        link->frame(subscribe("other"));
        for (int i = 0; i < 5; ++i)
            peers.tick();
        QVERIFY(link->received.complete("other", 1));
        QVERIFY(link->received.cursors.value("big").isEmpty());
        QCOMPARE(journal.reads.value("big"), 1);
        link->bulkBlocked = false;
        FrameCodec codec;
        QString error;
        Received all;
        for (int i = 0; i < 5; ++i)
            peers.tick();
        for (const auto& packet : std::as_const(link->sent)) {
            const auto frame = codec.receive(packet, 1, &error);
            QVERIFY2(error.isEmpty(), qPrintable(error));
            all.take(frame);
        }
        QVERIFY(all.complete("big", 2));
    }

    void sixteenSubscriptionsSentBeforeTheKeysAreKnownAllCount() {
        Journal journal;
        RemotePeers peers(journal.reader());
        std::function<void(const QJsonObject&)> answer;
        Signaling signaling(
            &peers, [&](const QString&, int, auto callback) { answer = callback; },
            [](const QByteArray&) { return QByteArray(64, 's'); });
        signaling.configure("workspace", "machine", 1, true);
        signaling.setForwardOnly(true);
        Received received;
        signaling.setRelaySender([&](const QJsonObject& message) {
            received.take(message.value("frame").toObject());
            return true;
        });
        const auto frame = [&](const QJsonObject& value) {
            signaling.receive({{"type", "frame"}, {"deviceId", "device"}, {"frame", value}});
        };
        const auto names = sessions(16);
        for (const auto& name : names) {
            journal.add(name, 1);
            frame(subscribe(name));
        }
        // The number held is still bounded: past 32 frames nothing more is kept.
        for (int i = 0; i < 16; ++i)
            frame({{"type", "unsubscribe"}, {"sessionId", "none"}});
        frame({{"type", "unsubscribe"}, {"sessionId", "s0"}});
        QVERIFY(answer);
        answer({{"id", "device"}, {"keyVersion", 1}, {"status", "active"}});
        peers.tick();
        peers.tick();
        for (const auto& name : names)
            QVERIFY2(received.complete(name, 1), qPrintable(name));
    }

    void theSocketStaysUnderItsBudgetWhileSixteenCatchUp() {
        Socket socket;
        const auto names = sessions(16);
        for (const auto& name : names)
            socket.journal.add(name, 400, 2 * 1024);
        const auto start = socket.time;
        socket.follow(names);
        socket.run(1000); // 50 s
        for (const auto& name : names)
            QVERIFY(socket.received.complete(name, 400));
        QCOMPARE(socket.peers.size(), 1);
        QVERIFY(socket.bytes() > 12 * 1024 * 1024);

        QVERIFY(socket.withinBudget());
        // After the first burst is spent, never above the ceiling.
        QVERIFY(socket.underCeiling(start + 3000));
        // The rate is used, not only respected.
        QVERIFY(socket.time - start >= 50'000);
        const auto took = socket.sent.last().at - start;
        QVERIFY2(took < (socket.bytes() - burst) * 1000 / rate + 5000,
                 qPrintable(QString::number(took)));
    }

    // What was not sent while the socket refused is not a new burst once it takes again.
    void aSocketThatRefusedForAWhileGetsNoNewBurst() {
        Socket socket;
        const auto names = sessions(16);
        for (const auto& name : names)
            socket.journal.add(name, 1000, 2 * 1024);
        const auto start = socket.time;
        socket.follow(names);
        socket.run(100);
        socket.refusing = true;
        socket.run(60); // 3 s
        socket.refusing = false;
        const auto before = socket.bytes();
        socket.run(100);
        QVERIFY(socket.bytes() - before > rate * 4);
        for (const auto& name : names)
            QVERIFY(socket.received.last(name) < 1000);
        QVERIFY(socket.underCeiling(start + 3000));
    }

    void newEventsGoAheadOfCatchingUpOnTheSocket() {
        Socket socket;
        socket.journal.add("live", 1);
        socket.follow({"live"});
        socket.run(1);
        const auto behind = sessions(15, "behind");
        for (const auto& name : behind)
            socket.journal.add(name, 1000, 2 * 1024);
        socket.follow(behind);
        socket.run(100);
        for (int i = 2; i <= 20; ++i) {
            socket.journal.add("live", 1, 4 * 1024);
            socket.peers.eventsChanged("live");
            socket.run(1);
            QVERIFY(socket.received.complete("live", i));
        }
        // A new event too large for what is left waits for the budget and nothing passes it in.
        socket.journal.add("live", 1, 60 * 1024);
        socket.peers.eventsChanged("live");
        socket.run(5);
        QVERIFY(socket.received.complete("live", 21));
    }

    void arefusedPageIsReadAgainFromItsCursorAndAnExpiryNamesWhatWasSent() {
        Socket socket;
        socket.journal.add("s", 1);
        socket.follow({"s"});
        socket.run(1);
        socket.refusing = true;
        socket.journal.add("s", 1);
        socket.peers.eventsChanged("s");
        socket.run(20);
        QCOMPARE(socket.peers.size(), 1);
        QCOMPARE(socket.received.last("s"), 1);
        socket.refusing = false;
        socket.run(1);
        QVERIFY(socket.received.complete("s", 2));

        socket.refusing = true;
        socket.journal.add("s", 1);
        socket.peers.eventsChanged("s");
        socket.run(1);
        socket.refusing = false;
        socket.time += RemotePeers::relayAuthorizationMs;
        socket.peers.tick();
        QCOMPARE(socket.peers.size(), 0);
        const auto gap = socket.sent.last().frame;
        QCOMPARE(gap.value("type").toString(), QStringLiteral("gap"));
        QCOMPARE(gap.value("afterCursor").toInteger(), 2);
    }

    // The budget is the device's: a link that opens again does not start with a new burst.
    void aLinkOpenedAgainDoesNotGetANewBurst() {
        Socket socket;
        const auto names = sessions(16);
        for (const auto& name : names)
            socket.journal.add(name, 400, 2 * 1024);
        socket.follow(names);
        socket.run(40);
        socket.peers.close(RemotePeers::relayId("device"), "relay_dropped");
        const auto before = socket.bytes();
        socket.open();
        socket.follow(names);
        socket.run(20); // 1 s
        QVERIFY(socket.bytes() - before <= ceiling);
    }

    // A large page waiting for the budget keeps its turn while small ones have more to send.
    void aLargePageIsNotStarvedBySmallOnes() {
        Socket socket;
        const auto small = sessions(15, "small");
        for (const auto& name : small)
            socket.journal.add(name, 4000, 2 * 1024);
        socket.journal.add("big", 40, 60 * 1024);
        socket.follow(small);
        socket.follow({"big"});
        socket.run(200); // 10 s
        QVERIFY2(socket.received.last("big") >= 3,
                 qPrintable(QString::number(socket.received.last("big"))));
        for (const auto& name : small)
            QVERIFY(socket.received.last(name) > 0);
        QVERIFY(socket.withinBudget());
    }

    // gap and session.reset are small, but they are messages: they count and wait like pages.
    void everyMessageOnTheSocketStaysInTheBudget() {
        qsizetype total = 0;
        RelayPeerLink link("device", [&](const QJsonObject& message) {
            total += QJsonDocument(message).toJson(QJsonDocument::Compact).size();
            return true;
        });
        link.pace(std::make_shared<SendPacing>([] { return qint64(1'000); }));
        const auto send = [&link](const QJsonObject& frame) {
            return link.send(
                {Channel::Events, QJsonDocument(frame).toJson(QJsonDocument::Compact), false});
        };
        const QJsonObject page{{"type", "events"}, {"content", QString(8 * 1024, u'x')}};
        while (total <= burst && send(page)) {
        }
        const auto pages = total;
        const QJsonObject gap{{"type", "gap"}, {"sessionId", "s"}, {"afterCursor", 1}};
        const QJsonObject reset{{"type", "session.reset"}, {"sessionId", "s"}};
        QVERIFY(send(gap)); // the pages left room for it
        while (total <= burst && (send(gap) || send(reset))) {
        }
        QVERIFY(total > pages);
        QVERIFY(total <= burst);
    }

    // What is read counts against a tick even when it cannot be sent yet.
    void eventsWaitingForBulkStillBoundWhatATickReads() {
        Journal journal;
        RemotePeers peers(journal.reader());
        auto* link = accept(peers);
        QVERIFY(link);
        link->bulkBlocked = true;
        for (const auto& name : sessions(16)) {
            journal.add(name, 1, 200 * 1024);
            link->frame(subscribe(name));
        }
        for (int i = 0; i < 20; ++i) {
            journal.reads.clear();
            peers.tick();
            QVERIFY2(journal.totalReads() <= 3, qPrintable(QString::number(journal.totalReads())));
        }
        link->bulkBlocked = false;
        for (int i = 0; i < 200; ++i)
            peers.tick();
        QCOMPARE(peers.size(), 1);
    }

    void aDirectLinkIsNotPaced() {
        Journal journal;
        RemotePeers peers(journal.reader());
        peers.setClock([at = QDateTime::currentMSecsSinceEpoch()] { return at; });
        auto* link = accept(peers);
        QVERIFY(link);
        for (const auto& name : sessions(16)) {
            journal.add(name, 400, 2 * 1024);
            link->frame(subscribe(name));
        }
        for (int i = 0; i < 100; ++i)
            peers.tick();
        QVERIFY(link->bytes > 4 * burst);
    }
};

QTEST_GUILESS_MAIN(PeerDeliveryTest)
#include "PeerDeliveryTest.moc"
