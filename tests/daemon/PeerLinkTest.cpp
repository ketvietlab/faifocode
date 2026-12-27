// faifocode_peer_link on its own: a real in-process libdatachannel pair, offerer against answerer,
// with the signals passed directly instead of through a relay. No session host, network or TURN.
#include "transport/FrameCodec.h"
#include "transport/SendQueue.h"
#include "transport/WebRtcPeerLink.h"

#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QUdpSocket>
#include <QtEndian>
#include <QtTest>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <openssl/err.h>
#include <openssl/sslerr.h>
#include <plog/Appenders/IAppender.h>
#include <plog/Converters/UTF8Converter.h>
#include <plog/Formatters/FuncMessageFormatter.h>
#include <plog/Logger.h>
#include <rtc/rtc.hpp>
#include <set>
#include <thread>
#include <vector>
#ifdef Q_OS_UNIX
#include <sys/resource.h>
#endif

using namespace faifocode::daemon::transport;

namespace {
QtMessageHandler previousHandler = nullptr;
const QString wrongFingerprint =
    QStringLiteral("sha-256 00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:"
                   "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF");

struct Inbox {
    QList<Packet> packets;
    FrameCodec codec;
    QList<QJsonObject> frames;
    QStringList errors;
    void attach(WebRtcPeerLink& link) {
        QObject::connect(&link, &PeerLink::received, &link,
                         [this](Channel channel, const QByteArray& bytes, bool binary) {
                             packets.append({channel, bytes, binary});
                             QString error;
                             const auto frame =
                                 codec.receive({channel, bytes, binary},
                                               QDateTime::currentMSecsSinceEpoch(), &error);
                             if (!error.isEmpty())
                                 errors.append(error);
                             else if (!frame.isEmpty())
                                 frames.append(frame);
                         });
    }
};

// Wires two links as the relay would, optionally rewriting the answer before the offerer sees it.
// Keeps this thread asleep, so that nothing is taken, until the link holds a full queue, however
// long the machine needs to fill it, then a second more for a link that reads past it to show that.
void holdUntilFull(const WebRtcPeerLink& link) {
    const QDeadlineTimer filling(10'000);
    while (link.queuedMessages() < 64 && !filling.hasExpired())
        QThread::msleep(10);
    QThread::msleep(1000);
}

struct Pair {
    WebRtcPeerLink offerer;
    WebRtcPeerLink answerer;
    Inbox offererInbox, answererInbox;
    QString expected; // empty: the answerer's real fingerprint
    std::function<QString(QString)> rewriteAnswer = [](QString sdp) { return sdp; };
    bool answerAccepted{false};
    bool answerRefused{false};

    Pair() {
        offererInbox.attach(offerer);
        answererInbox.attach(answerer);
        QObject::connect(&offerer, &WebRtcPeerLink::localDescription, &answerer,
                         [this](const QString& sdp) { answerer.answer(sdp, {}); });
        QObject::connect(
            &answerer, &WebRtcPeerLink::localDescription, &offerer, [this](const QString& sdp) {
                const auto print = expected.isEmpty() ? answerer.localFingerprint() : expected;
                if (offerer.acceptAnswer(rewriteAnswer(sdp), print))
                    answerAccepted = true;
                else
                    answerRefused = true;
            });
        QObject::connect(
            &offerer, &WebRtcPeerLink::localCandidate, &answerer,
            [this](const QString& c, const QString& mid) { answerer.candidate(c, mid); });
        QObject::connect(
            &answerer, &WebRtcPeerLink::localCandidate, &offerer,
            [this](const QString& c, const QString& mid) { offerer.candidate(c, mid); });
    }
};

QJsonObject frameOfSize(qsizetype size) {
    QJsonObject frame{{"type", "blob"}, {"payload", QString()}};
    const auto overhead = QJsonDocument(frame).toJson(QJsonDocument::Compact).size();
    frame["payload"] = QString(size - overhead, 'x');
    return frame;
}

// Pushes packets through the production send queue, refilling on writable().
void pump(WebRtcPeerLink& link, SendQueue& queue) {
    QObject::connect(&link, &PeerLink::writable, &link, [&] { queue.flush(link); });
    queue.flush(link);
}

// Holds libdatachannel threads at chosen log lines. The callback given to rtc::InitLogger runs
// under one lock, so a thread held there stops every other thread at its next line; an appender
// added to the library's logger itself does not.
struct SctpStartGate final : plog::IAppender {
    std::atomic<bool> armed{false};
    std::thread::id caller; // the thread applying the answer
    std::mutex mutex;
    std::condition_variable changed;
    int starts = 0;     // SCTP transports being created, on every thread
    int poolStarts = 0; // those of them on the library's own threads
    bool callerArrived = false;
    bool callerStarted = false;
    bool held = false; // the caller waited until both links' threads were creating theirs

    void write(const plog::Record& record) override {
        if (!armed.load())
            return;
        const std::string message =
            plog::UTF8Converter::convert(plog::FuncMessageFormatter::format(record));
        const auto has = [&](const char* part) { return message.find(part) != std::string::npos; };
        const bool onCaller = std::this_thread::get_id() == caller;
        std::unique_lock lock(mutex);
        if (!onCaller && has("Changed ICE state to connected")) {
            // ICE connecting before the answer is recorded would leave DTLS for the caller to
            // start, after this gate.
            changed.wait_for(lock, std::chrono::seconds(2), [this] { return callerArrived; });
        } else if (has("Starting SCTP transport")) {
            ++starts;
            if (onCaller) {
                callerStarted = true;
                changed.notify_all();
            } else {
                ++poolStarts;
                changed.notify_all();
                // The caller cannot follow while it waits for this thread's transport.
                changed.wait_for(lock, std::chrono::milliseconds(500),
                                 [this] { return callerStarted; });
            }
        } else if (onCaller && has("Remote description set")) {
            callerArrived = true;
            changed.notify_all();
            held =
                changed.wait_for(lock, std::chrono::seconds(5), [this] { return poolStarts >= 2; });
        }
    }
};
// Never destroyed: library threads may still log while the process exits.
SctpStartGate* const sctpStartGate = new SctpStartGate;
} // namespace

class PeerLinkTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        // Each opened native link logs its selected path (covered by the daemon peer suite);
        // how many lines a run logs depends on ICE timing, so drop only those.
        previousHandler = qInstallMessageHandler(
            [](QtMsgType type, const QMessageLogContext& context, const QString& message) {
                if (type == QtInfoMsg && message.startsWith(QLatin1String("ice-path ")))
                    return;
                previousHandler(type, context, message);
            });
        // The logger's appenders cannot change while threads are logging, so the library's one
        // and the gate are both added before any link exists. The level stays as it was.
        const auto level = plog::get() ? static_cast<rtc::LogLevel>(plog::get()->getMaxSeverity())
                                       : rtc::LogLevel::None;
        rtc::InitLogger(level, [](rtc::LogLevel, const std::string&) {});
        plog::get()->addAppender(sctpStartGate);
    }

    void fingerprintsAreNormalizedAndWeakDigestsRefused() {
        const auto lower = wrongFingerprint.toLower();
        QCOMPARE(WebRtcPeerLink::normalizedFingerprint(lower), wrongFingerprint);
        QCOMPARE(WebRtcPeerLink::normalizedFingerprint("  " + wrongFingerprint + " "),
                 wrongFingerprint);
        QVERIFY(WebRtcPeerLink::normalizedFingerprint("sha-1 00:11:22:33:44:55:66:77:88:99:"
                                                      "AA:BB:CC:DD:EE:FF:00:11:22:33")
                    .isEmpty());
        QVERIFY(WebRtcPeerLink::normalizedFingerprint("sha-256 00:11").isEmpty());
        QVERIFY(WebRtcPeerLink::normalizedFingerprint(wrongFingerprint.left(20)).isEmpty());
        QVERIFY(WebRtcPeerLink::normalizedFingerprint({}).isEmpty());
    }

    void roleIsFixedByTheFirstCall() {
        QTest::failOnWarning(QRegularExpression(".*"));
        WebRtcPeerLink link;
        QVERIFY(!link.acceptAnswer("v=0", wrongFingerprint)); // no offer yet: ignored, not closed
        QVERIFY(link.offer({}));
        QVERIFY(!link.offer({}));
        QVERIFY(!link.answer("v=0", {}));
        QVERIFY(!link.send({Channel::Control, "{\"type\":\"ping\"}", false}));
        link.close();
    }

    void offererAndAnswererCarryFramesOnEveryChannelBothWays() {
        Pair pair;
        QSignalSpy offererOpened(&pair.offerer, &PeerLink::opened);
        QSignalSpy answererOpened(&pair.answerer, &PeerLink::opened);
        QVERIFY(pair.offerer.offer({}));
        QTRY_VERIFY_WITH_TIMEOUT(offererOpened.count() == 1 && answererOpened.count() == 1, 10'000);
        QVERIFY(pair.answerAccepted);
        QVERIFY(!pair.offerer.localFingerprint().isEmpty());
        QCOMPARE(WebRtcPeerLink::normalizedFingerprint(pair.offerer.localFingerprint()),
                 pair.offerer.localFingerprint());
        QVERIFY(pair.offerer.localFingerprint() != pair.answerer.localFingerprint());

        // SCTP keeps order within a channel, not between channels, so each message arrives before
        // the next one is sent.
        for (const auto channel : {Channel::Control, Channel::Events, Channel::Bulk}) {
            const auto down = QJsonObject{{"type", "down"}, {"channel", int(channel)}};
            const auto up = QJsonObject{{"type", "up"}, {"channel", int(channel)}};
            QVERIFY(pair.offerer.send(FrameCodec::encode(down, channel, 1).first()));
            QVERIFY(pair.answerer.send(FrameCodec::encode(up, channel, 1).first()));
            QTRY_COMPARE_WITH_TIMEOUT(pair.answererInbox.packets.size(), int(channel) + 1, 5000);
            QTRY_COMPARE_WITH_TIMEOUT(pair.offererInbox.packets.size(), int(channel) + 1, 5000);
        }
        QTRY_COMPARE_WITH_TIMEOUT(pair.answererInbox.packets.size(), 3, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(pair.offererInbox.packets.size(), 3, 5000);
        for (int i = 0; i < 3; ++i) {
            QCOMPARE(pair.answererInbox.packets.at(i).channel, Channel(i));
            QCOMPARE(pair.answererInbox.frames.at(i).value("type"), "down");
            QCOMPARE(pair.answererInbox.frames.at(i).value("channel").toInt(), i);
            QCOMPARE(pair.offererInbox.packets.at(i).channel, Channel(i));
            QCOMPARE(pair.offererInbox.frames.at(i).value("type"), "up");
            QCOMPARE(pair.offererInbox.frames.at(i).value("channel").toInt(), i);
        }

        // A transfer of exactly the current limit passes in both directions.
        const auto largest = frameOfSize(FrameCodec::transferLimit);
        SendQueue offererQueue, answererQueue;
        QVERIFY(offererQueue.append(FrameCodec::encode(largest, Channel::Bulk, 7)));
        QVERIFY(answererQueue.append(FrameCodec::encode(largest, Channel::Bulk, 8)));
        pump(pair.offerer, offererQueue);
        pump(pair.answerer, answererQueue);
        QTRY_COMPARE_WITH_TIMEOUT(pair.answererInbox.frames.size(), 4, 30'000);
        QTRY_COMPARE_WITH_TIMEOUT(pair.offererInbox.frames.size(), 4, 30'000);
        QCOMPARE(pair.answererInbox.frames.last(), largest);
        QCOMPARE(pair.offererInbox.frames.last(), largest);
        QVERIFY(pair.answererInbox.errors.isEmpty());
        QVERIFY(pair.offererInbox.errors.isEmpty());

        // One byte more: the sender's codec refuses it, and a receiver refuses a peer that
        // streams it anyway, at the part that crosses the limit.
        QVERIFY(FrameCodec::encode(frameOfSize(FrameCodec::transferLimit + 1), Channel::Bulk, 9)
                    .isEmpty());
        const auto oversized = QJsonDocument(frameOfSize(FrameCodec::transferLimit + 1))
                                   .toJson(QJsonDocument::Compact);
        constexpr qsizetype partSize = FrameCodec::messageLimit - 12;
        QList<Packet> forged;
        quint32 index = 0;
        for (qsizetype offset = 0; offset < oversized.size(); offset += partSize, ++index) {
            QByteArray packet(12, '\0');
            qToBigEndian(quint64(9), packet.data());
            const bool last = offset + partSize >= oversized.size();
            qToBigEndian(index | (last ? 0x80000000U : 0U), packet.data() + 8);
            packet.append(oversized.mid(offset, partSize));
            forged.append({Channel::Bulk, packet, true});
        }
        SendQueue forgedQueue;
        QVERIFY(forgedQueue.append(forged));
        QObject::disconnect(&pair.offerer, &PeerLink::writable, nullptr, nullptr);
        pump(pair.offerer, forgedQueue);
        QTRY_VERIFY_WITH_TIMEOUT(pair.answererInbox.errors.contains("invalid_transfer_sequence"),
                                 30'000);
        QCOMPARE(pair.answererInbox.frames.size(), 4);
        pair.offerer.close();
        pair.answerer.close();
    }

    void aWrongExpectedFingerprintRefusesTheAnswer() {
        Pair pair;
        pair.expected = wrongFingerprint;
        QSignalSpy closed(&pair.offerer, &PeerLink::closed);
        QSignalSpy opened(&pair.offerer, &PeerLink::opened);
        QVERIFY(pair.offerer.offer({}));
        QTRY_VERIFY_WITH_TIMEOUT(pair.answerRefused, 10'000);
        QCOMPARE(closed.count(), 1);
        QCOMPARE(pair.offerer.closeReason(), QStringLiteral("answer_refused"));
        QVERIFY(!pair.offerer.send({Channel::Control, "{\"type\":\"ping\"}", false}));
        QTest::qWait(500);
        QCOMPARE(opened.count(), 0);
        QVERIFY(pair.offererInbox.packets.isEmpty());
        QVERIFY(pair.answererInbox.packets.isEmpty());
        pair.answerer.close();
    }

    void aCertificateThatDoesNotMatchTheExpectedFingerprintNeverOpens() {
        // The relay rewrites the answer's fingerprint to the one the caller expects; the
        // answerer's actual certificate then fails DTLS, so nothing passes either way.
        Pair pair;
        pair.expected = wrongFingerprint;
        pair.rewriteAnswer = [](QString sdp) {
            return sdp.replace(QRegularExpression("a=fingerprint:[^\r\n]+"),
                               "a=fingerprint:" + wrongFingerprint);
        };
        QSignalSpy closed(&pair.offerer, &PeerLink::closed);
        QSignalSpy opened(&pair.offerer, &PeerLink::opened);
        connect(&pair.answerer, &PeerLink::opened, &pair.answerer,
                [&] { pair.answerer.send({Channel::Control, "{\"type\":\"welcome\"}", false}); });
        QVERIFY(pair.offerer.offer({}));
        QTRY_VERIFY_WITH_TIMEOUT(pair.answerAccepted, 10'000);
        QTRY_COMPARE_WITH_TIMEOUT(closed.count(), 1, 20'000);
        QCOMPARE(pair.offerer.closeReason(), QStringLiteral("connection_failed"));
        QCOMPARE(opened.count(), 0);
        QVERIFY(!pair.offerer.send({Channel::Control, "{\"type\":\"ping\"}", false}));
        QVERIFY(pair.offererInbox.packets.isEmpty());
        QVERIFY(pair.answererInbox.packets.isEmpty());
        pair.answerer.close();
    }

    void closingWhileNegotiatingIsSafe() {
        {
            // Before the offer is even described.
            WebRtcPeerLink link;
            QSignalSpy closed(&link, &PeerLink::closed);
            QVERIFY(link.offer({}));
            link.close();
            link.close();
            QCOMPARE(closed.count(), 1);
            QVERIFY(!link.acceptAnswer("v=0", wrongFingerprint));
            QVERIFY(!link.candidate("candidate:1 1 UDP 1 127.0.0.1 9 typ host", "0"));
            QTest::qWait(200);
            QCOMPARE(closed.count(), 1);
        }
        {
            // After the answer, during ICE and DTLS, from either side.
            for (const bool offererCloses : {true, false}) {
                Pair pair;
                auto& closer = offererCloses ? pair.offerer : pair.answerer;
                QSignalSpy closerOpened(&closer, &PeerLink::opened);
                QSignalSpy closerClosed(&closer, &PeerLink::closed);
                // Runs right after the offerer applied the answer, before any native event.
                connect(&pair.answerer, &WebRtcPeerLink::localDescription, &pair.answerer,
                        [&] { closer.close(); });
                QVERIFY(pair.offerer.offer({}));
                QTRY_VERIFY_WITH_TIMEOUT(pair.answerAccepted, 10'000);
                QTest::qWait(500);
                // Only the closing side is bound by its own close(). The other one learns of it
                // from the network, and its native threads may finish connecting first.
                QCOMPARE(closerOpened.count(), 0);
                QCOMPARE(closerClosed.count(), 1);
                QVERIFY(pair.offererInbox.packets.isEmpty());
                QVERIFY(pair.answererInbox.packets.isEmpty());
            }
        }
        {
            // Destroyed with native callbacks still queued.
            auto* offerer = new WebRtcPeerLink;
            auto* answerer = new WebRtcPeerLink;
            connect(offerer, &WebRtcPeerLink::localDescription, answerer,
                    [answerer](const QString& sdp) { answerer->answer(sdp, {}); });
            connect(answerer, &WebRtcPeerLink::localDescription, offerer,
                    [offerer, answerer](const QString& sdp) {
                        offerer->acceptAnswer(sdp, answerer->localFingerprint());
                        delete offerer;
                    });
            QPointer<WebRtcPeerLink> watch(offerer);
            QVERIFY(offerer->offer({}));
            QTRY_VERIFY_WITH_TIMEOUT(watch.isNull(), 10'000);
            delete answerer;
            QTest::qWait(300);
        }
    }

    void aBusyReceiverSlowsTheSenderInsteadOfClosingTheLink() {
        auto pair = std::make_unique<Pair>();
        QSignalSpy offererOpened(&pair->offerer, &PeerLink::opened);
        QSignalSpy answererOpened(&pair->answerer, &PeerLink::opened);
        QSignalSpy offererClosed(&pair->offerer, &PeerLink::closed);
        QSignalSpy answererClosed(&pair->answerer, &PeerLink::closed);
        QVERIFY(pair->offerer.offer({}));
        QTRY_VERIFY_WITH_TIMEOUT(offererOpened.count() == 1 && answererOpened.count() == 1, 10'000);
        QList<QByteArray> received;
        connect(&pair->answerer, &PeerLink::received, this,
                [&](Channel, const QByteArray& bytes, bool) { received.append(bytes); });
        constexpr int count = 256; // four times what a link holds for its thread
        constexpr qsizetype size = 32 * 1024;
        // Sends and then keeps this thread busy, so that nothing is taken while it arrives.
        const auto flood = [&] {
            bool sent = true;
            for (int i = 0; i < count; ++i)
                sent = pair->offerer.send({Channel::Bulk, QByteArray(size, char(i)), true}) && sent;
            holdUntilFull(pair->answerer);
            return sent;
        };
        QVERIFY(flood());
        QCOMPARE(pair->answerer.queuedMessages(), 64);
        QVERIFY(pair->offerer.buffered(Channel::Bulk) > 0); // the sender had to wait
        QTRY_COMPARE_WITH_TIMEOUT(received.size(), count, 10'000);
        for (int i = 0; i < count; ++i)
            QCOMPARE(received.at(i), QByteArray(size, char(i)));
        QCOMPARE(offererClosed.count() + answererClosed.count(), 0);
        // Closing a full link, which reads nothing, must not wait for anything either.
        QVERIFY(flood());
        pair->answerer.close();
        QCOMPARE(answererClosed.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(offererClosed.count(), 1, 10'000);
        pair.reset();
    }

    // Every way a link ends used to be the same "link_closed" in the log.
    void aLinkKnowsWhyItEnded() {
        Pair pair;
        QSignalSpy offererOpened(&pair.offerer, &PeerLink::opened);
        QSignalSpy answererOpened(&pair.answerer, &PeerLink::opened);
        QVERIFY(pair.offerer.offer({}));
        QTRY_VERIFY_WITH_TIMEOUT(offererOpened.count() == 1 && answererOpened.count() == 1, 10'000);
        QVERIFY(pair.answerer.closeReason().isEmpty());
        QSignalSpy closed(&pair.answerer, &PeerLink::closed);
        pair.offerer.close();
        QCOMPARE(pair.offerer.closeReason(), QStringLiteral("closed_here"));
        QTRY_COMPARE_WITH_TIMEOUT(closed.count(), 1, 10'000);
        // Its channels or the whole connection, whichever news arrives first.
        QVERIFY2(pair.answerer.closeReason() == QLatin1String("channel_closed") ||
                     pair.answerer.closeReason() == QLatin1String("connection_closed"),
                 qUtf8Printable(pair.answerer.closeReason()));
    }

    void aBusyLinkCanBeDestroyed() {
        auto pair = std::make_unique<Pair>();
        QSignalSpy offererOpened(&pair->offerer, &PeerLink::opened);
        QSignalSpy answererOpened(&pair->answerer, &PeerLink::opened);
        QVERIFY(pair->offerer.offer({}));
        QTRY_VERIFY_WITH_TIMEOUT(offererOpened.count() == 1 && answererOpened.count() == 1, 10'000);
        for (int i = 0; i < 256; ++i)
            QVERIFY(pair->offerer.send({Channel::Bulk, QByteArray(32 * 1024, 'x'), true}));
        QThread::msleep(1000);
        pair.reset(); // full, and not reading from SCTP
        QTest::qWait(300);
    }

    // An answering link hears of its channels before its thread does. What arrives before that
    // thread takes them counts against the same bound, and all of it is delivered.
    void messagesThatArrivedBeforeTheLinkThreadTookTheChannelsStayBounded() {
        constexpr int count = 1000;
        WebRtcPeerLink answerer;
        QObject relay; // takes the calls of the library's threads to this one
        // Holds back the link's own thread until it took a message, so that they pile up.
        struct SlowThread final : QObject {
            bool slow = true;
            bool eventFilter(QObject*, QEvent* event) override {
                if (slow && event->type() == QEvent::MetaCall)
                    QThread::msleep(200);
                return false;
            }
        } filter;
        answerer.installEventFilter(&filter);
        QSignalSpy closed(&answerer, &PeerLink::closed);
        int received = 0;
        int queued = 0; // the most the link held for its thread
        connect(&answerer, &PeerLink::received, &relay, [&] {
            filter.slow = false;
            queued = std::max(queued, answerer.queuedMessages());
            ++received;
        });
        rtc::Configuration config;
        config.disableAutoNegotiation = true;
        rtc::PeerConnection sender(config); // a peer that does not wait for the link
        connect(&answerer, &WebRtcPeerLink::localDescription, &relay, [&](const QString& sdp) {
            sender.setRemoteDescription(rtc::Description(sdp.toStdString(), "answer"));
        });
        connect(&answerer, &WebRtcPeerLink::localCandidate, &relay,
                [&](const QString& candidate, const QString& mid) {
                    if (!candidate.isEmpty())
                        sender.addRemoteCandidate(
                            rtc::Candidate(candidate.toStdString(), mid.toStdString()));
                });
        sender.onLocalDescription([&](rtc::Description description) {
            const auto sdp = QString::fromStdString(std::string(description));
            QMetaObject::invokeMethod(
                &relay, [&, sdp] { answerer.answer(sdp, {}); }, Qt::QueuedConnection);
        });
        sender.onLocalCandidate([&](rtc::Candidate candidate) {
            const auto text = QString::fromStdString(std::string(candidate));
            const auto mid = QString::fromStdString(candidate.mid());
            QMetaObject::invokeMethod(
                &relay, [&, text, mid] { answerer.candidate(text, mid); }, Qt::QueuedConnection);
        });
        const auto control = sender.createDataChannel("control");
        const auto events = sender.createDataChannel("events");
        const auto bulk = sender.createDataChannel("bulk");
        control->onOpen([channel = control.get()] {
            for (int i = 0; i < count; ++i)
                channel->send(rtc::binary(32 * 1024));
        });
        sender.setLocalDescription(rtc::Description::Type::Offer);
        QTRY_COMPARE_WITH_TIMEOUT(received, count, 20'000);
        QCOMPARE(closed.count(), 0);
        QVERIFY2(queued > 32 && queued <= 64, qPrintable(QString::number(queued)));
        sender.resetCallbacks();
        control->resetCallbacks();
    }

    // An ICE socket must not share its port with an IPv4 socket, which would receive everything
    // sent over IPv4. macOS hands out such ports unless IPv4 is asked first.
    void iceSocketsNeverTakeAPortAnIpv4SocketHolds() {
#ifdef Q_OS_UNIX
        rlimit files{};
        QCOMPARE(getrlimit(RLIMIT_NOFILE, &files), 0);
        const auto restoreFiles = qScopeGuard([files] { setrlimit(RLIMIT_NOFILE, &files); });
        rlimit more = files;
        more.rlim_cur = std::min<rlim_t>(4096, files.rlim_max);
        QCOMPARE(setrlimit(RLIMIT_NOFILE, &more), 0);
        // Leaves descriptors for the links and everything else this process opens.
        const int sockets =
            int(std::min<rlim_t>(more.rlim_cur - std::min<rlim_t>(more.rlim_cur, 256), 1500));
        QVERIFY2(sockets >= 250, "this case needs a limit of at least 506 open files");
#else
        constexpr int sockets = 1500;
#endif
        // Fewer held ports are hit less often, so more links are made: as many hits are expected.
        const int links = 150 * 1500 / sockets;
        std::vector<std::unique_ptr<QUdpSocket>> holders;
        std::set<int> held;
        for (int i = 0; i < sockets; ++i) {
            auto socket = std::make_unique<QUdpSocket>();
            QVERIFY2(socket->bind(QHostAddress::AnyIPv4, 0), qPrintable(socket->errorString()));
            held.insert(socket->localPort());
            holders.push_back(std::move(socket));
        }
        for (int i = 0; i < links; ++i) {
            WebRtcPeerLink link;
            QSignalSpy candidates(&link, &WebRtcPeerLink::localCandidate);
            QVERIFY(link.offer({}));
            QTRY_VERIFY_WITH_TIMEOUT(!candidates.isEmpty(), 10000);
            const QString candidate = candidates.first().first().toString();
            const int port = candidate.section(QLatin1Char(' '), 5, 5).toInt();
            QVERIFY2(port > 0, qPrintable(candidate));
            QVERIFY2(!held.contains(port), qPrintable(candidate));
        }
    }

    void closingDuringATransferIsSafe() {
        auto pair = std::make_unique<Pair>();
        QSignalSpy offererOpened(&pair->offerer, &PeerLink::opened);
        QSignalSpy answererOpened(&pair->answerer, &PeerLink::opened);
        QSignalSpy answererClosed(&pair->answerer, &PeerLink::closed);
        QVERIFY(pair->offerer.offer({}));
        QTRY_VERIFY_WITH_TIMEOUT(offererOpened.count() == 1 && answererOpened.count() == 1, 10'000);
        SendQueue queue;
        QVERIFY(queue.append(
            FrameCodec::encode(frameOfSize(FrameCodec::transferLimit), Channel::Bulk, 3)));
        pump(pair->offerer, queue);
        QTRY_VERIFY_WITH_TIMEOUT(pair->answererInbox.packets.size() > 4, 10'000);
        QVERIFY(!queue.empty());
        pair->offerer.close();
        QVERIFY(!pair->offerer.send({Channel::Control, "{\"type\":\"ping\"}", false}));
        QTRY_COMPARE_WITH_TIMEOUT(answererClosed.count(), 1, 10'000);
        QVERIFY(pair->answererInbox.frames.isEmpty());
        // Destroy both while the answerer may still hold queued deliveries.
        pair.reset();
        QTest::qWait(300);
    }

    void rawTransferOfFourMiBArrivesWhole() {
        QByteArray bytes(4'194'304, Qt::Uninitialized);
        for (qsizetype i = 0; i < bytes.size(); ++i)
            bytes[i] = char(i * 31 % 251);
        const auto packets = FrameCodec::encodeTransfer(0x0102030405060708ULL, bytes);
        QVERIFY(packets.size() > 1);
        FrameCodec codec;
        QString error;
        for (qsizetype i = 0; i + 1 < packets.size(); ++i) {
            QVERIFY(packets.at(i).binary);
            QCOMPARE(packets.at(i).channel, Channel::Bulk);
            QVERIFY(packets.at(i).bytes.size() <= FrameCodec::messageLimit);
            QVERIFY(!codec.receiveTransfer(packets.at(i), 1'000, &error));
            QVERIFY(error.isEmpty());
        }
        const auto done = codec.receiveTransfer(packets.last(), 1'000, &error);
        QVERIFY(error.isEmpty());
        QVERIFY(done);
        QCOMPARE(done->transferId, 0x0102030405060708ULL);
        QCOMPARE(done->bytes, bytes);
        // A transfer with a single part is complete at once.
        const auto one =
            codec.receiveTransfer(FrameCodec::encodeTransfer(9, "abc").first(), 0, &error);
        QVERIFY(one && one->transferId == 9 && one->bytes == "abc");
    }

    void rawTransferEncodingRefusesBadInput() {
        QVERIFY(FrameCodec::encodeTransfer(0, "x").isEmpty());
        QVERIFY(FrameCodec::encodeTransfer(1, {}).isEmpty());
        QVERIFY(FrameCodec::encodeTransfer(1, QByteArray(FrameCodec::transferLimit + 1, 'x'))
                    .isEmpty());
        QVERIFY(
            !FrameCodec::encodeTransfer(1, QByteArray(FrameCodec::transferLimit, 'x')).isEmpty());
    }

    void fourInterleavedRawTransfersAndAFifth() {
        const QByteArray body(3 * (FrameCodec::messageLimit - 12), 'b');
        QList<QList<Packet>> transfers;
        for (quint64 id = 1; id <= 5; ++id)
            transfers.append(FrameCodec::encodeTransfer(id, body + QByteArray::number(id)));
        FrameCodec codec;
        QString error;
        QList<quint64> completed;
        for (qsizetype part = 0; part < transfers.first().size(); ++part)
            for (qsizetype id = 0; id < 4; ++id) {
                const auto done = codec.receiveTransfer(transfers.at(id).at(part), 0, &error);
                QVERIFY2(error.isEmpty(), qPrintable(error));
                if (done) {
                    QCOMPARE(done->bytes, body + QByteArray::number(id + 1));
                    completed.append(done->transferId);
                }
                // The fifth may not start while four are open.
                if (part == 0 && id == 3) {
                    QVERIFY(!codec.receiveTransfer(transfers.at(4).first(), 0, &error));
                    QCOMPARE(error, QStringLiteral("transfer_limit"));
                }
            }
        QCOMPARE(completed, (QList<quint64>{1, 2, 3, 4}));
        // Once the others finished, the fifth fits.
        std::optional<FrameCodec::CompletedTransfer> fifth;
        for (const auto& packet : transfers.at(4))
            fifth = codec.receiveTransfer(packet, 0, &error);
        QVERIFY(error.isEmpty());
        QVERIFY(fifth && fifth->transferId == 5);
    }

    void rawTransfersKeepTheFrameLimits() {
        FrameCodec codec;
        QString error;
        QVERIFY(!codec.receiveTransfer({Channel::Bulk, "{\"type\":\"x\"}", false}, 0, &error));
        QCOMPARE(error, QStringLiteral("invalid_transfer"));
        const auto packets =
            FrameCodec::encodeTransfer(4, QByteArray(2 * FrameCodec::messageLimit, 'z'));
        QVERIFY(!codec.receiveTransfer({Channel::Control, packets.first().bytes, true}, 0, &error));
        QCOMPARE(error, QStringLiteral("invalid_transfer"));
        QVERIFY(!codec.receiveTransfer(packets.at(1), 0, &error));
        QCOMPARE(error, QStringLiteral("transfer_limit"));
        QVERIFY(!codec.receiveTransfer(packets.first(), 0, &error));
        QVERIFY(error.isEmpty());
        QVERIFY(!codec.receiveTransfer(packets.at(2), 0, &error));
        QCOMPARE(error, QStringLiteral("invalid_transfer_sequence"));
        QVERIFY(!codec.receiveTransfer(
            {Channel::Bulk, QByteArray(FrameCodec::messageLimit + 1, 'x'), true}, 0, &error));
        QCOMPARE(error, QStringLiteral("frame_limit"));
    }

    void transfersExpireAfterTheCodecTimeout() {
        const auto packets =
            FrameCodec::encodeTransfer(6, QByteArray(2 * FrameCodec::messageLimit, 'e'));
        QCOMPARE(packets.size(), 3);
        QString error;
        const auto check = [&](FrameCodec& codec, qint64 timeout) {
            QVERIFY(!codec.receiveTransfer(packets.at(0), 0, &error));
            QVERIFY(!codec.receiveTransfer(packets.at(1), timeout, &error));
            QVERIFY(error.isEmpty());
            QVERIFY(!codec.receiveTransfer(packets.at(2), timeout + 1, &error));
            QCOMPARE(error, QStringLiteral("frame_limit"));
            codec.clear();
        };
        FrameCodec standard;
        check(standard, FrameCodec::defaultTransferTimeoutMs);
        FrameCodec longer(300'000);
        check(longer, 300'000);
        // The JSON path expires on the same clock.
        FrameCodec json;
        const auto frame =
            FrameCodec::encode(frameOfSize(2 * FrameCodec::messageLimit), Channel::Bulk, 8);
        QVERIFY(json.receive(frame.at(0), 0, &error).isEmpty() && error.isEmpty());
        QVERIFY(json.receive(frame.at(1), 30'001, &error).isEmpty());
        QCOMPARE(error, QStringLiteral("frame_limit"));
    }

    // A DTLS server can get the ClientHello as soon as its transport listens; without an MTU by
    // then the handshake fails and the link never opens (cmake/patches). Nothing public happens
    // between the two steps, so the library's own log is where their order shows.
    void dtlsTransportsSetTheMtuBeforeTheyListen() {
        std::mutex mutex;
        std::set<std::thread::id> starting; // inside DtlsTransport::start(), MTU not yet set
        int mtuFirst = 0, listenedFirst = 0;
        rtc::InitLogger(rtc::LogLevel::Verbose, [&](rtc::LogLevel, const std::string& message) {
            const auto has = [&](const char* part) {
                return message.find(part) != std::string::npos;
            };
            std::lock_guard lock(mutex);
            const auto thread = std::this_thread::get_id();
            if (has("DtlsTransport::start@") && has("Starting DTLS transport"))
                starting.insert(thread);
            else if (has("DTLS MTU set to"))
                mtuFirst += int(starting.erase(thread));
            else if (has("Registering incoming callback"))
                listenedFirst += int(starting.erase(thread));
        });
        const auto silence = qScopeGuard(
            [] { rtc::InitLogger(rtc::LogLevel::None, [](rtc::LogLevel, const std::string&) {}); });
        Pair pair;
        QSignalSpy offererOpened(&pair.offerer, &PeerLink::opened);
        QSignalSpy answererOpened(&pair.answerer, &PeerLink::opened);
        QVERIFY(pair.offerer.offer({}));
        QTRY_VERIFY_WITH_TIMEOUT(offererOpened.count() == 1 && answererOpened.count() == 1, 10'000);
        std::lock_guard lock(mutex);
        QCOMPARE(listenedFirst, 0);
        QCOMPARE(mtuFirst, 2); // both transports were seen
    }

    // The offerer's SCTP transport may be started by the DTLS transport's Connected callback and
    // by the thread applying the answer, when DTLS connects while that thread is still there
    // (cmake/patches). Two starts make two transports, and destroying one stops the DTLS
    // transport under the other. Here the applying thread is held until the callback is inside.
    void anAnswerAppliedAsDtlsConnectsStartsOneSctpTransport() {
        rtc::InitLogger(rtc::LogLevel::Verbose, [](rtc::LogLevel, const std::string&) {});
        SctpStartGate& gate = *sctpStartGate;
        const auto silence = qScopeGuard([] {
            sctpStartGate->armed = false;
            rtc::InitLogger(rtc::LogLevel::None, [](rtc::LogLevel, const std::string&) {});
        });
        gate.caller = std::this_thread::get_id();
        Pair pair;
        // The answer is applied by hand, once the answerer holds a candidate: the gate stops the
        // thread that would deliver one, and ICE cannot connect without it.
        QObject::disconnect(&pair.answerer, &WebRtcPeerLink::localDescription, &pair.offerer,
                            nullptr);
        QSignalSpy answers(&pair.answerer, &WebRtcPeerLink::localDescription);
        // Connected after the pair's own relay, so a counted candidate has reached the answerer.
        QSignalSpy offered(&pair.offerer, &WebRtcPeerLink::localCandidate);
        QSignalSpy offererOpened(&pair.offerer, &PeerLink::opened);
        QSignalSpy answererOpened(&pair.answerer, &PeerLink::opened);
        QSignalSpy offererClosed(&pair.offerer, &PeerLink::closed);
        QSignalSpy answererClosed(&pair.answerer, &PeerLink::closed);
        QVERIFY(pair.offerer.offer({}));
        QTRY_VERIFY_WITH_TIMEOUT(!answers.isEmpty() && !offered.isEmpty(), 10'000);
        gate.armed = true;
        QVERIFY(pair.offerer.acceptAnswer(answers.first().first().toString(),
                                          pair.answerer.localFingerprint()));
        const auto closed = [&] { return offererClosed.count() + answererClosed.count(); };
        QTRY_VERIFY_WITH_TIMEOUT(
            closed() > 0 || (offererOpened.count() == 1 && answererOpened.count() == 1), 10'000);
        gate.armed = false;
        const std::lock_guard lock(gate.mutex);
        QVERIFY(gate.held);       // the callback was creating it while the answer was being applied
        QCOMPARE(gate.starts, 2); // one for each link
        QCOMPARE(closed(), 0);
    }

    // Pool threads serve every connection, so an error one leaves in OpenSSL's per-thread queue
    // meets the next SSL_read on that thread; closing a link during its handshake leaves one
    // (cmake/patches). Here one is planted on the reading thread just before every such read.
    void aStaleOpenSslErrorDoesNotCloseALink() {
        std::atomic<int> planted = 0;
        rtc::InitLogger(rtc::LogLevel::Verbose, [&](rtc::LogLevel, const std::string& message) {
            if (message.find("DTLS reading") == std::string::npos)
                return;
            ERR_raise(ERR_LIB_SSL, SSL_R_SHUTDOWN_WHILE_IN_INIT);
            ++planted;
        });
        const auto silence = qScopeGuard(
            [] { rtc::InitLogger(rtc::LogLevel::None, [](rtc::LogLevel, const std::string&) {}); });
        Pair pair;
        QSignalSpy offererOpened(&pair.offerer, &PeerLink::opened);
        QSignalSpy answererOpened(&pair.answerer, &PeerLink::opened);
        QSignalSpy offererClosed(&pair.offerer, &PeerLink::closed);
        QSignalSpy answererClosed(&pair.answerer, &PeerLink::closed);
        QVERIFY(pair.offerer.offer({}));
        const auto closed = [&] { return offererClosed.count() + answererClosed.count(); };
        QTRY_VERIFY_WITH_TIMEOUT(
            closed() > 0 || (offererOpened.count() == 1 && answererOpened.count() == 1), 10'000);
        QCOMPARE(closed(), 0);
        QVERIFY(planted.load() >= 2); // both transports read with an error waiting
    }

    // A full link holds none of the library's threads. Making a link needs one of them, for its
    // certificate, while the caller waits, so this would never return otherwise. Keep it last: it
    // restarts the library with the fewest threads it accepts.
    void aNewLinkOpensWhileOtherLinksAreFull() {
        using namespace std::chrono_literals;
        QTest::qWait(300); // links of earlier cases finish closing
        QVERIFY(rtc::Cleanup().wait_for(10s) == std::future_status::ready);
        rtc::SetThreadPoolSize(2);
        const auto restore = qScopeGuard([] { rtc::SetThreadPoolSize(0); });
        std::array<Pair, 2> full;
        for (auto& pair : full) {
            QSignalSpy offererOpened(&pair.offerer, &PeerLink::opened);
            QSignalSpy answererOpened(&pair.answerer, &PeerLink::opened);
            QVERIFY(pair.offerer.offer({}));
            QTRY_VERIFY_WITH_TIMEOUT(offererOpened.count() == 1 && answererOpened.count() == 1,
                                     10'000);
        }
        for (auto& pair : full)
            for (int i = 0; i < 128; ++i)
                QVERIFY(pair.offerer.send({Channel::Bulk, QByteArray(32 * 1024, 'x'), true}));
        for (auto& pair : full)
            holdUntilFull(pair.answerer);
        for (auto& pair : full)
            QCOMPARE(pair.answerer.queuedMessages(), 64);
        Pair fresh;
        QSignalSpy opened(&fresh.offerer, &PeerLink::opened);
        QVERIFY(fresh.offerer.offer({}));
        QTRY_COMPARE_WITH_TIMEOUT(opened.count(), 1, 10'000);
        for (auto& pair : full)
            QTRY_COMPARE_WITH_TIMEOUT(pair.answererInbox.packets.size(), 128, 10'000);
    }
};

QTEST_GUILESS_MAIN(PeerLinkTest)
#include "PeerLinkTest.moc"
