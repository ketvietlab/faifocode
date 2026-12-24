// A data channel must keep resending until its data is acknowledged. usrsctp counts its running
// retransmission timers, and only arms a new one after a timeout that resends nothing when that
// count is zero. This drives two associations over in-memory packets, with the timers fired by
// hand, to force the interleaving that used to count one timer twice.

#include <QtTest>

#include <usrsctp.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace {
using namespace std::chrono_literals;

constexpr std::uint16_t Port = 5000;
// Every retransmission timeout is this long; firing a little more than that expires one.
constexpr std::uint32_t RtoMs = 2000;
constexpr std::uint32_t PastRtoMs = RtoMs + 100;
// Held back on each packet while the associations settle, so that they measure a round trip
// far longer than the age of the data they send later.
constexpr auto WarmUpDelay = 400ms;

struct Endpoint {
    struct socket* sock = nullptr;
};

struct Packet {
    Endpoint* from = nullptr;
    QByteArray bytes;
};

struct Wire {
    std::mutex mutex;
    std::deque<Packet> queue;
    Endpoint a;
    Endpoint b;
    // Runs on the sending thread, inside usrsctp, before the packet is queued.
    std::function<void(const Packet&)> onPacket;
};

Wire* wire = nullptr;

int output(void* address, void* buffer, size_t length, std::uint8_t, std::uint8_t) {
    const Packet packet{static_cast<Endpoint*>(address),
                        QByteArray(static_cast<const char*>(buffer), qsizetype(length))};
    if (wire->onPacket)
        wire->onPacket(packet);
    const std::lock_guard lock(wire->mutex);
    wire->queue.push_back(packet);
    return 0;
}

bool carriesData(const QByteArray& bytes) {
    // A common header of 12 bytes, then chunks: type, flags, 16-bit length, padded to 4.
    for (qsizetype offset = 12; offset + 4 <= bytes.size();) {
        if (bytes.at(offset) == 0)
            return true;
        const qsizetype length = qFromBigEndian<std::uint16_t>(bytes.constData() + offset + 2);
        if (length < 4)
            break;
        offset += (length + 3) & ~3;
    }
    return false;
}

std::deque<Packet> takePackets() {
    const std::lock_guard lock(wire->mutex);
    return std::exchange(wire->queue, {});
}

// One trip across the wire: what is queued now arrives after `delay`, with timers kept in step.
void deliver(std::chrono::milliseconds delay) {
    const auto packets = takePackets();
    std::this_thread::sleep_for(delay);
    usrsctp_handle_timers(std::uint32_t(delay.count()));
    for (const Packet& packet : packets) {
        Endpoint* to = packet.from == &wire->a ? &wire->b : &wire->a;
        usrsctp_conninput(to, packet.bytes.constData(), size_t(packet.bytes.size()), 0);
    }
}

sockaddr_conn addressOf(Endpoint& endpoint) {
    sockaddr_conn address{};
    address.sconn_family = AF_CONN;
    address.sconn_port = qToBigEndian(Port);
    address.sconn_addr = &endpoint;
#ifdef __APPLE__
    address.sconn_len = sizeof(address);
#endif
    return address;
}

template <typename Value> bool setOption(Endpoint& endpoint, int option, const Value& value) {
    return usrsctp_setsockopt(endpoint.sock, IPPROTO_SCTP, option, &value, sizeof(value)) == 0;
}

bool open(Endpoint& endpoint) {
    usrsctp_register_address(&endpoint);
    endpoint.sock =
        usrsctp_socket(AF_CONN, SOCK_STREAM, IPPROTO_SCTP, nullptr, nullptr, 0, nullptr);
    if (!endpoint.sock || usrsctp_set_non_blocking(endpoint.sock, 1) != 0)
        return false;
    sctp_rtoinfo rto{};
    rto.srto_initial = RtoMs;
    rto.srto_min = RtoMs;
    rto.srto_max = RtoMs;
    const int noDelay = 1;
    if (!setOption(endpoint, SCTP_RTOINFO, rto) || !setOption(endpoint, SCTP_NODELAY, noDelay))
        return false;
    sockaddr_conn address = addressOf(endpoint);
    return usrsctp_bind(endpoint.sock, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
}

bool established(Endpoint& endpoint) {
    sctp_status status{};
    socklen_t length = sizeof(status);
    return usrsctp_getsockopt(endpoint.sock, IPPROTO_SCTP, SCTP_STATUS, &status, &length) == 0 &&
           status.sstat_state == SCTP_ESTABLISHED;
}

bool send(Endpoint& endpoint, const QByteArray& message) {
    return usrsctp_sendv(endpoint.sock, message.constData(), size_t(message.size()), nullptr, 0,
                         nullptr, 0, SCTP_SENDV_NOINFO, 0) == message.size();
}

qsizetype receive(Endpoint& endpoint) {
    qsizetype total = 0;
    char buffer[8192];
    for (;;) {
        sockaddr_conn from{};
        socklen_t fromLength = sizeof(from);
        sctp_rcvinfo info{};
        socklen_t infoLength = sizeof(info);
        unsigned int infoType = 0;
        int flags = 0;
        const auto count =
            usrsctp_recvv(endpoint.sock, buffer, sizeof(buffer), reinterpret_cast<sockaddr*>(&from),
                          &fromLength, &info, &infoLength, &infoType, &flags);
        if (count <= 0)
            return total;
        total += qsizetype(count);
    }
}
} // namespace

class SctpRetransmissionTest : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase() {
        wire = new Wire;
        usrsctp_init_nothreads(0, output, nullptr);
        // The test fires more timeouts in a row than a real link would survive by default.
        usrsctp_sysctl_set_sctp_assoc_rtx_max_default(100);
        usrsctp_sysctl_set_sctp_path_rtx_max_default(100);
    }

    void cleanupTestCase() {
        wire->onPacket = {};
        for (Endpoint* endpoint : {&wire->a, &wire->b}) {
            if (endpoint->sock)
                usrsctp_close(endpoint->sock);
            usrsctp_deregister_address(endpoint);
        }
        for (int attempt = 0; attempt < 10 && usrsctp_finish() != 0; ++attempt)
            usrsctp_handle_timers(PastRtoMs);
        // Left alive: usrsctp may still hold the addresses if it did not finish.
    }

    void dataIsResentAfterATimeoutRacedASecondPacket() {
        QVERIFY(open(wire->a));
        QVERIFY(open(wire->b));
        for (Endpoint* endpoint : {&wire->a, &wire->b}) {
            sockaddr_conn address = addressOf(*endpoint);
            usrsctp_connect(endpoint->sock, reinterpret_cast<sockaddr*>(&address), sizeof(address));
        }
        for (int trip = 0; trip < 20 && !(established(wire->a) && established(wire->b)); ++trip)
            deliver(WarmUpDelay);
        QVERIFY(established(wire->a) && established(wire->b));
        QVERIFY(send(wire->a, QByteArray(100, 'w')));
        for (int trip = 0; trip < 4; ++trip)
            deliver(WarmUpDelay);
        QCOMPARE(receive(wire->b), 100);
        takePackets();

        // The message leaves in several packets, each sent with the association locked and after
        // the retransmission timer was armed. Fire that timer while the first one is leaving: its
        // handler waits for the lock, and the next packet arms the timer again.
        std::thread timeout;
        std::atomic<bool> timeoutRan = false;
        std::atomic<bool> handlerWasWaiting = false;
        int dataPackets = 0;
        wire->onPacket = [&](const Packet& packet) {
            if (packet.from != &wire->a || !carriesData(packet.bytes) || ++dataPackets != 1)
                return;
            timeout = std::thread([&] {
                usrsctp_handle_timers(PastRtoMs);
                timeoutRan = true;
            });
            std::this_thread::sleep_for(300ms);
            handlerWasWaiting = !timeoutRan.load();
        };
        const QByteArray message(4000, 'm');
        const bool sent = send(wire->a, message);
        if (timeout.joinable())
            timeout.join();
        wire->onPacket = {};
        QVERIFY(sent);
        QVERIFY2(dataPackets >= 2, qPrintable(QString::number(dataPackets)));
        QVERIFY(handlerWasWaiting);

        // Lose everything in flight, then time out while the data is still too young to resend.
        takePackets();
        usrsctp_handle_timers(PastRtoMs);
        for (const Packet& packet : takePackets())
            QVERIFY(packet.from != &wire->a || !carriesData(packet.bytes));

        // It must still be resent once it is old enough.
        bool resent = false;
        for (int attempt = 0; attempt < 8 && !resent; ++attempt) {
            std::this_thread::sleep_for(1s);
            usrsctp_handle_timers(PastRtoMs);
            const std::lock_guard lock(wire->mutex);
            for (const Packet& packet : wire->queue)
                resent = resent || (packet.from == &wire->a && carriesData(packet.bytes));
        }
        QVERIFY2(resent, "no retransmission: the data was left without a timer");
        qsizetype received = 0;
        for (int trip = 0; trip < 20 && received < message.size(); ++trip) {
            deliver(100ms);
            received += receive(wire->b);
        }
        QCOMPARE(received, message.size());
    }
};

QTEST_GUILESS_MAIN(SctpRetransmissionTest)
#include "SctpRetransmissionTest.moc"
