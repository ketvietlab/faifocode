// How long a new event waits to be sent when a link follows 1, 8 or 16 conversations: the number
// of 50 ms ticks from the journal change to the frame, on a link with room.
#include "PeerDeliveryFixture.h"
#include <QtTest>

using namespace faifocode::daemon::transport;
using namespace faifocode::daemon::transport::test;

class PeerLatencyTest final : public QObject {
    Q_OBJECT
  private slots:
    void newEventsOfEveryConversation_data() {
        QTest::addColumn<int>("followed");
        for (const int followed : {1, 8, 16})
            QTest::addRow("%d", followed) << followed;
    }
    void newEventsOfEveryConversation() {
        QFETCH(int, followed);
        Journal journal;
        RemotePeers peers(journal.reader());
        auto* link = accept(peers);
        QVERIFY(link);
        const auto names = sessions(followed);
        for (const auto& name : names) {
            journal.add(name, 1);
            link->frame(subscribe(name));
        }
        for (int i = 0; i < 40; ++i)
            peers.tick();
        for (const auto& name : names) {
            QCOMPARE(link->received.last(name), 1);
            journal.add(name, 1);
            peers.eventsChanged(name);
        }
        QHash<QString, int> waited;
        for (int tick = 1; tick <= 40 && waited.size() < followed; ++tick) {
            peers.tick();
            for (const auto& name : names)
                if (!waited.contains(name) && link->received.last(name) == 2)
                    waited.insert(name, tick);
        }
        QCOMPARE(waited.size(), followed);
        int total = 0, longest = 0;
        for (const auto ticks : std::as_const(waited)) {
            total += ticks;
            longest = std::max(longest, ticks);
        }
        qInfo("%d conversations: average %.0f ms, longest %d ms", followed, 50.0 * total / followed,
              50 * longest);
        QCOMPARE(longest, 1);
    }
};

QTEST_GUILESS_MAIN(PeerLatencyTest)
#include "PeerLatencyTest.moc"
