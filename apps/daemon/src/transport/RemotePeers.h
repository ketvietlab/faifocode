#pragma once

#include "transport/FrameCodec.h"
#include "transport/SendQueue.h"
#include <QJsonArray>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <functional>
#include <memory>

namespace faifocode::daemon::transport {
struct EventPage {
    QJsonArray events;
    qint64 nextCursor{0};
    qint64 generation{0};
    bool live{false};
    bool reset{false};
};

// Owns authenticated links; signaling verifies signatures before admitting one.
class RemotePeers final : public QObject {
    Q_OBJECT
  public:
    // Events of (session, generation) after a cursor, at most `maxBytes` of them as JSON but
    // always at least one.
    using Reader = std::function<EventPage(const QString& session, qint64 generation, qint64 cursor,
                                           qsizetype maxBytes)>;
    using Clock = std::function<qint64()>;
    explicit RemotePeers(Reader reader, QObject* parent = nullptr);
    // Milliseconds since the epoch; tests drive grant and relay expiry with their own clock.
    void setClock(Clock clock) { clock_ = std::move(clock); }
    bool accept(const QString& id, const QString& device, int keyVersion, const QJsonObject& grant,
                PeerLink* link, qint64 epoch);
    // A device reached through the relay socket, admitted by the caller only once its keys match
    // its pin on this host. The link may read sessions (session.read) and nothing else: no hello,
    // no commands. Its authorization ends relayAuthorizationMs after the latest subscribe; each
    // subscription then gets gap before the link closes.
    static constexpr qint64 relayAuthorizationMs = 10 * 60'000;
    static QString relayId(const QString& device) { return "relay:" + device; }
    bool acceptRelay(const QString& device, int keyVersion, PeerLink* link, qint64 epoch);
    // Closes relay links whose device is not in `activeDevices` (device id -> key version) or
    // whose key version differs from the one it was admitted with.
    void retainRelay(const QHash<QString, int>& activeDevices);
    // Closes the device's relay link now, as its pin was removed or replaced.
    void closeRelay(const QString& device);
    void closeRelay();
    PeerLink* link(const QString& id) const;
    bool renew(const QString& id, const QJsonObject& grant);
    void revoke(const QString& device);
    void closeAll();
    // `detail` is a more specific reason for the log; the other end is told `reason` only.
    void close(const QString& id, const QString& reason, const QString& detail = {});
    bool authorized(const QString& id, const QJsonObject& command) const;
    bool send(const QString& id, QJsonObject frame, Channel channel = Channel::Control);
    void completed(const QString& id, const QString& commandId);
    void tick();
    void eventsChanged(const QString& sessionId);
    int size() const { return int(peers_.size()); }
    // #126: the 50 ms tick runs only while a peer is connecting or connected.
    bool ticking() const { return timer_.isActive(); }
    static bool validGrant(const QJsonObject& grant, const QString& id, const QString& device,
                           int version, qint64 now);

  signals:
    void command(const QString& connectionId, const QJsonObject& command);
    void ended(const QString& connectionId, const QString& reason);

  private:
    struct Subscription {
        qint64 generation{0};
        qint64 cursor{0};
        bool live{false};
        bool dirty{true};
        // When it was last read, in the link's own count; the longest waiting goes first.
        quint64 served{0};
        // It waits for an idle bulk channel: a transfer of its is on the way, which a later
        // page must not overtake, or its next event is one and another transfer holds the channel.
        bool transfer{false};
    };
    struct Peer {
        QString device;
        int version{0};
        QJsonObject grant;
        QPointer<PeerLink> link;
        qint64 epoch{0};
        qint64 created{0};
        qint64 lastPing{0};
        QString pingNonce;
        int missedPongs{0};
        quint64 served{0};
        qint64 inputWindow{0};
        int inputFrames{0};
        bool hello{false};
        bool relay{false};
        qint64 relayUntil{0};
        FrameCodec codec;
        SendQueue queue;
        QHash<QString, Subscription> subscriptions;
        QSet<QString> commands;
        quint64 nextTransfer{1};
    };
    void receive(const QString& id, Channel channel, const QByteArray& bytes, bool binary);
    bool current(const QString& id, const Peer& peer) const;
    void expireRelay(const QString& id, Peer& peer);
    void attach(const QString& id, const std::shared_ptr<Peer>& peer, PeerLink* link);
    // One tick's event pages for a link; see RemotePeersDelivery.cpp.
    void deliver(const QString& id, const std::shared_ptr<Peer>& peer);
    // Done: nothing more for this subscription now. More: it has further events. Stop: the link
    // takes no more this tick.
    enum class Step { Done, More, Stop };
    Step publish(const QString& id, const std::shared_ptr<Peer>& peer, const QString& session,
                 bool catchingUp, qsizetype& spent);
    qint64 now() const { return clock_(); }
    Reader reader_;
    Clock clock_;
    QHash<QString, std::shared_ptr<Peer>> peers_;
    // By device; one entry per paired device that used the message socket.
    QHash<QString, std::shared_ptr<SendPacing>> pacing_;
    QTimer timer_;
};
} // namespace faifocode::daemon::transport
