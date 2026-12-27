// ICE gives a path up only after about 40 s, so this runs beside the other peer link tests.
#include "transport/WebRtcPeerLink.h"

#include <QSignalSpy>
#include <QtTest>

using namespace faifocode::daemon::transport;

namespace {
QString withoutCandidates(const QString& sdp) {
    QStringList lines = sdp.split(QStringLiteral("\r\n"));
    lines.removeIf(
        [](const QString& line) { return line.startsWith(QLatin1String("a=candidate")); });
    return lines.join(QStringLiteral("\r\n"));
}
} // namespace

class PeerLinkIceFailureTest final : public QObject {
    Q_OBJECT
  private slots:
    void aLinkWithoutAPathSaysIceFailed() {
        WebRtcPeerLink offerer;
        WebRtcPeerLink answerer;
        connect(&offerer, &WebRtcPeerLink::localDescription, &answerer,
                [&](const QString& sdp) { answerer.answer(withoutCandidates(sdp), {}); });
        connect(&answerer, &WebRtcPeerLink::localDescription, &offerer, [&](const QString& sdp) {
            offerer.acceptAnswer(withoutCandidates(sdp), answerer.localFingerprint());
            // An address that answers nothing (TEST-NET-1), for ICE to fail on.
            offerer.candidate(QStringLiteral("candidate:1 1 UDP 2122317823 192.0.2.1 9 typ host"),
                              QStringLiteral("0"));
        });
        QSignalSpy closed(&offerer, &PeerLink::closed);
        QVERIFY(offerer.offer({}));
        QTRY_COMPARE_WITH_TIMEOUT(closed.count(), 1, 80'000);
        QCOMPARE(offerer.closeReason(), QStringLiteral("ice_failed"));
        answerer.close();
    }
};

QTEST_GUILESS_MAIN(PeerLinkIceFailureTest)
#include "PeerLinkIceFailureTest.moc"
