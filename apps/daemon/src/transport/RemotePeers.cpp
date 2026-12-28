#include "transport/RemotePeers.h"
#include "FaifoCodeProductVersion.h"
#include "transport/RelayPeerLink.h"
#include <QDateTime>
#include <QJsonDocument>
#include <QSet>
#include <QUuid>

namespace faifocode::daemon::transport {
namespace {
qint64 timeOf(const QJsonValue& value) {
    return QDateTime::fromString(value.toString(), Qt::ISODateWithMs).toMSecsSinceEpoch();
}
} // namespace
RemotePeers::RemotePeers(Reader reader, QObject* parent)
    : QObject(parent), reader_(std::move(reader)),
      clock_([] { return QDateTime::currentMSecsSinceEpoch(); }) {
    timer_.setInterval(50);
    connect(&timer_, &QTimer::timeout, this, &RemotePeers::tick);
}

bool RemotePeers::validGrant(const QJsonObject& grant, const QString& id, const QString& device,
                             int version, qint64 at) {
    const auto expires = timeOf(grant.value("expiresAt"));
    const auto issued = timeOf(grant.value("issuedAt"));
    return grant.value("connectionId") == id && !id.isEmpty() &&
           grant.value("deviceId") == device && !device.isEmpty() && version > 0 &&
           grant.value("credentialEpoch").toInteger() == version &&
           !grant.value("workspaceId").toString().isEmpty() &&
           !grant.value("machineId").toString().isEmpty() &&
           !grant.value("ownerSubjectId").toString().isEmpty() &&
           grant.value("capabilities").isArray() && issued > 0 && issued <= at + 30'000 &&
           expires > at && expires - issued <= 10 * 60'000 && expires > issued;
}

bool RemotePeers::accept(const QString& id, const QString& device, int version,
                         const QJsonObject& grant, PeerLink* link, qint64 epoch) {
    if (!link || peers_.contains(id) || peers_.size() >= 8 ||
        !validGrant(grant, id, device, version, now()))
        return false;
    for (const auto& peer : peers_)
        if (peer->device == device && !peer->hello)
            return false; // One pending replacement per device.
    auto peer = std::make_shared<Peer>();
    peer->device = device;
    peer->version = version;
    peer->grant = grant;
    peer->link = link;
    peer->epoch = epoch;
    link->setDiagnosticEpoch(epoch);
    peer->created = now();
    peer->lastPing = now();
    attach(id, peer, link);
    return true;
}

bool RemotePeers::acceptRelay(const QString& device, int version, PeerLink* link, qint64 epoch) {
    const auto id = relayId(device);
    if (!link || device.isEmpty() || version <= 0 || peers_.contains(id) || peers_.size() >= 8)
        return false;
    auto peer = std::make_shared<Peer>();
    peer->device = device;
    peer->version = version;
    peer->grant = {{"deviceId", device}, {"capabilities", QJsonArray{"session.read"}}};
    peer->link = link;
    peer->epoch = epoch;
    link->setDiagnosticEpoch(epoch);
    peer->created = now();
    peer->lastPing = now();
    peer->hello = true;
    peer->relay = true;
    peer->relayUntil = now() + relayAuthorizationMs;
    attach(id, peer, link);
    return true;
}

void RemotePeers::expireRelay(const QString& id, Peer& peer) {
    // Past its authorization the link sends nothing else: each subscription gets gap, so the
    // client subscribes again after its cursor, then the link closes.
    for (auto it = peer.subscriptions.cbegin(); it != peer.subscriptions.cend(); ++it) {
        const QJsonObject gap{{"type", "gap"},
                              {"sessionId", it.key()},
                              {"afterCursor", it->cursor},
                              {"epoch", peer.epoch}};
        peer.link->send({Channel::Control, QJsonDocument(gap).toJson(QJsonDocument::Compact)});
    }
    close(id, "peer_expired");
}

PeerLink* RemotePeers::link(const QString& id) const {
    const auto peer = peers_.value(id);
    return peer ? peer->link.data() : nullptr;
}

bool RemotePeers::current(const QString& id, const Peer& peer) const {
    return peer.relay ? peer.relayUntil > now()
                      : validGrant(peer.grant, id, peer.device, peer.version, now());
}

void RemotePeers::attach(const QString& id, const std::shared_ptr<Peer>& peer, PeerLink* link) {
    peers_.insert(id, peer);
    link->setParent(this);
    connect(link, &PeerLink::received, this,
            [this, id](Channel ch, const QByteArray& bytes, bool binary) {
                receive(id, ch, bytes, binary);
            });
    connect(link, &PeerLink::closed, this,
            [this, id, link] { close(id, "link_closed", link->closeReason()); });
    connect(link, &PeerLink::writable, this, &RemotePeers::tick);
    timer_.start();
}

bool RemotePeers::renew(const QString& id, const QJsonObject& grant) {
    const auto peer = peers_.value(id);
    if (!peer || peer->relay || !validGrant(grant, id, peer->device, peer->version, now()) ||
        grant.value("workspaceId") != peer->grant.value("workspaceId") ||
        grant.value("machineId") != peer->grant.value("machineId") ||
        grant.value("ownerSubjectId") != peer->grant.value("ownerSubjectId") ||
        grant.value("capabilities") != peer->grant.value("capabilities"))
        return false;
    peer->grant = grant;
    return true;
}

bool RemotePeers::authorized(const QString& id, const QJsonObject& command) const {
    const auto peer = peers_.value(id);
    if (!peer || peer->relay || !peer->hello || !current(id, *peer))
        return false;
    const auto kind = command.value("kind").toString();
    // Commands on a worktree before its conversation exists are part of creating one, and carry
    // the session.create capability as they do through the relay.
    const bool creating = kind == "worktree.branches.read" ||
                          kind == "worktree.configuration.read" || kind == "session.prepare";
    // ADR 0116 §2: a team command names `teams.read` or `teams.write`; which one its kind needs
    // is checked where it is opened, as for the mailbox.
    const bool team = kind.startsWith("team.");
    const auto named = command.value("capability").toString();
    const auto expected =
        kind.startsWith("workspace.files.") || kind == "session.resource.resolve"
            ? QStringLiteral("workspace.files.read")
        : creating ? QStringLiteral("session.create")
        : team && (named == QStringLiteral("teams.read") || named == QStringLiteral("teams.write"))
            ? named
            : kind;
    const auto content = command.value("content").toObject();
    return !kind.isEmpty() && kind != "session.delete" && !(team && expected == kind) &&
           command.value("id").toString().size() <= 128 &&
           !command.value("id").toString().isEmpty() &&
           !command.value("idempotencyKey").toString().isEmpty() &&
           command.value("capability") == expected &&
           peer->grant.value("capabilities").toArray().contains(expected) &&
           command.value("workspaceId") == peer->grant.value("workspaceId") &&
           command.value("machineId") == peer->grant.value("machineId") &&
           content.value("senderDeviceId") == peer->device &&
           content.value("senderKeyVersion").toInt() == peer->version &&
           (!command.contains("ownerSubjectId") ||
            command.value("ownerSubjectId") == peer->grant.value("ownerSubjectId")) &&
           (!command.contains("credentialEpoch") ||
            command.value("credentialEpoch") == peer->grant.value("credentialEpoch"));
}

void RemotePeers::receive(const QString& id, Channel channel, const QByteArray& bytes,
                          bool binary) {
    auto peer = peers_.value(id);
    if (!peer)
        return;
    if (!current(id, *peer)) {
        if (peer->relay) {
            expireRelay(id, *peer);
            return;
        }
        close(id, "grant_expired");
        return;
    }
    if (now() - peer->inputWindow >= 1000) {
        peer->inputWindow = now();
        peer->inputFrames = 0;
    }
    if (++peer->inputFrames > 256) {
        close(id, "frame_rate_limit");
        return;
    }
    QString error;
    const auto frame = peer->codec.receive({channel, bytes, binary}, now(), &error);
    if (!error.isEmpty()) {
        close(id, error);
        return;
    }
    if (frame.isEmpty())
        return;
    const auto type = frame.value("type").toString();
    if (peer->relay && !RelayPeerLink::clientFrame(type)) {
        close(id, "unsupported_frame");
        return;
    }
    if ((!binary && channel != Channel::Control) || (binary && type != "command")) {
        close(id, "wrong_channel");
        return;
    }
    if (!peer->hello) {
        if (type != "hello" || frame.value("connectionId") != id ||
            !frame.value("capabilities").toArray().contains("transport.webrtc/1")) {
            close(id, "hello_required");
            return;
        }
        peer->hello = true;
        for (const auto& otherId : peers_.keys())
            if (otherId != id && peers_.value(otherId)->device == peer->device)
                close(otherId, "superseded");
        // ADR 0116 §2: the phone sends team commands on this link only when its grant holds
        // a team capability; otherwise one would close the link.
        const auto granted = peer->grant.value("capabilities").toArray();
        QJsonArray offered{"transport.webrtc/1"};
        if (granted.contains(QStringLiteral("teams.read")) ||
            granted.contains(QStringLiteral("teams.write"))) {
            offered.append(QStringLiteral("teams.remote/1"));
            offered.append(QStringLiteral("teams.planning_view/1"));
            offered.append(QStringLiteral("teams.refresh/1"));
        }
        send(id, {{"type", "welcome"},
                  {"connectionId", id},
                  {"capabilities", offered},
                  {"daemonVersion", FAIFOCODE_PRODUCT_VERSION}});
    } else if (type == "command") {
        auto command = frame.value("command").toObject();
        if (!authorized(id, command)) {
            close(id, "command_forbidden");
            return;
        }
        const auto commandId = command.value("id").toString();
        if (peer->commands.contains(commandId))
            return;
        if (peer->commands.size() >= 32) {
            close(id, "command_limit");
            return;
        }
        // Routing metadata is generated here, never accepted from the peer.
        command.remove("_peerConnection");
        command.remove("claimToken");
        command.insert("attempt", 0);
        command.insert("ownerSubjectId", peer->grant.value("ownerSubjectId"));
        command.insert("credentialEpoch", peer->grant.value("credentialEpoch"));
        peer->commands.insert(commandId);
        emit this->command(id, command);
    } else if (type == "subscribe") {
        const auto session = frame.value("sessionId").toString();
        const auto generation = frame.value("sessionGeneration").toInteger(-1);
        const auto cursor = frame.value("afterCursor").toInteger(-1);
        if (!peer->grant.value("capabilities").toArray().contains("session.read") ||
            session.isEmpty() || session.size() > 128 || generation < 1 || cursor < 0 ||
            (!peer->subscriptions.contains(session) && peer->subscriptions.size() >= 16)) {
            close(id, "subscription_forbidden");
            return;
        }
        peer->subscriptions.insert(session, {generation, cursor, false});
        if (peer->relay)
            peer->relayUntil = now() + relayAuthorizationMs;
    } else if (type == "unsubscribe") {
        peer->subscriptions.remove(frame.value("sessionId").toString());
    } else if (type == "ping") {
        send(id, {{"type", "pong"}, {"nonce", frame.value("nonce").toString().left(128)}});
    } else if (type == "pong" && frame.value("nonce") == peer->pingNonce) {
        peer->missedPongs = 0;
        peer->pingNonce.clear();
    } else if (type == "close") {
        close(id, "client_closed");
    } else if (type != "pong") {
        close(id, "unsupported_frame");
    }
}

bool RemotePeers::send(const QString& id, QJsonObject frame, Channel channel) {
    const auto peer = peers_.value(id);
    if (!peer || !peer->link || !peer->hello || !current(id, *peer))
        return false;
    frame.insert("epoch", peer->epoch);
    const auto packets = FrameCodec::encode(frame, channel, peer->nextTransfer++);
    if (packets.isEmpty()) {
        close(id, "send_queue_full");
        return false;
    }
    if (!peer->queue.append(packets)) {
        const auto session = frame.value("sessionId").toString();
        if (channel != Channel::Events || !peer->subscriptions.contains(session)) {
            close(id, "send_queue_full");
            return false;
        }
        // A full live queue drops this subscriber's events; the client subscribes again
        // after the cursor it last applied.
        const auto after = peer->subscriptions.take(session).cursor;
        send(id, {{"type", "gap"}, {"sessionId", session}, {"afterCursor", after}});
        return false;
    }
    peer->queue.flush(*peer->link);
    return true;
}

void RemotePeers::completed(const QString& id, const QString& commandId) {
    if (auto peer = peers_.value(id))
        peer->commands.remove(commandId);
}

void RemotePeers::tick() {
    for (const auto& id : peers_.keys()) {
        const auto peer = peers_.value(id);
        if (!peer || !peer->link)
            continue;
        if (peer->relay && !current(id, *peer)) {
            expireRelay(id, *peer);
            continue;
        }
        if (!current(id, *peer) || (!peer->hello && now() - peer->created > 10'000) ||
            peer->codec.expire(now())) {
            close(id, "peer_expired");
            continue;
        }
        if (!peer->hello)
            continue;
        peer->queue.flush(*peer->link);
        // Relay links carry event frames only; the socket has its own liveness check.
        if (!peer->relay && now() - peer->lastPing >= 15'000) {
            if (peer->missedPongs >= 3) {
                close(id, "ping_timeout");
                continue;
            }
            peer->lastPing = now();
            ++peer->missedPongs;
            peer->pingNonce = QUuid::createUuid().toString(QUuid::WithoutBraces);
            send(id, {{"type", "ping"}, {"nonce", peer->pingNonce}});
        }
        // One bounded page per tick; never accumulate the journal behind a slow transport.
        if (!peer->queue.empty() || peer->link->buffered(Channel::Bulk) != 0)
            continue;
        const auto sessions = peer->subscriptions.keys();
        if (!sessions.isEmpty()) {
            const auto session = sessions.at(peer->nextSubscription++ % sessions.size());
            auto& sub = peer->subscriptions[session];
            if (sub.live && !sub.dirty)
                continue;
            sub.dirty = false;
            publish(id, *peer, session, sub);
        }
    }
}

namespace {
// Relay links carry no transfers: a page shrinks to the events that fit one message.
constexpr qsizetype relayPageBudget = FrameCodec::messageLimit - 1024;
} // namespace

void RemotePeers::publish(const QString& id, Peer& peer, const QString& session,
                          Subscription& sub) {
    auto page = reader_(session, sub.generation, sub.cursor);
    if (page.reset) {
        send(id, {{"type", "session.reset"},
                  {"sessionId", session},
                  {"sessionGeneration", page.generation}});
        peer.subscriptions.remove(session);
        return;
    }
    if (peer.relay && !page.events.isEmpty()) {
        QJsonArray events;
        qsizetype size = 0;
        for (const auto& event : std::as_const(page.events)) {
            size += QJsonDocument(event.toObject()).toJson(QJsonDocument::Compact).size() + 1;
            if (size > relayPageBudget)
                break;
            events.append(event);
        }
        if (events.isEmpty()) {
            // One event above the message limit: the client resumes after it.
            const auto after = page.events.first().toObject().value("cursor").toInteger();
            peer.subscriptions.remove(session);
            send(id, {{"type", "gap"}, {"sessionId", session}, {"afterCursor", after}});
            return;
        }
        if (events.size() < page.events.size()) {
            page.nextCursor = events.last().toObject().value("cursor").toInteger();
            page.live = false;
            page.events = events;
        }
    }
    if (page.events.isEmpty() && (sub.live || !page.live))
        return;
    const QJsonObject body{
        {"events", page.events}, {"nextCursor", page.nextCursor}, {"hasMore", !page.live}};
    if (send(id, {{"type", "events"}, {"sessionId", session}, {"page", body}, {"live", page.live}},
             Channel::Events)) {
        sub.cursor = page.nextCursor;
        sub.live = page.live;
    }
}

void RemotePeers::eventsChanged(const QString& sessionId) {
    for (const auto& peer : peers_) {
        auto sub = peer->subscriptions.find(sessionId);
        if (sub != peer->subscriptions.end())
            sub->dirty = true;
    }
}

void RemotePeers::close(const QString& id, const QString& reason, const QString& detail) {
    const auto peer = peers_.take(id);
    if (!peer)
        return;
    // The connection id is random per attempt; no device, address or key is logged. A link over
    // the relay socket has the device's id in its own, so it goes without one.
    // The other end is told `reason`; the log also gets what is known only here.
    qInfo("peer %s closed: %s, %s, %lld ms after it was admitted",
          peer->relay ? "on the relay socket" : qUtf8Printable(id),
          qUtf8Printable(detail.isEmpty() ? reason : detail),
          peer->hello ? "in use" : "before its hello", now() - peer->created);
    if (peer->link) {
        peer->link->disconnect(this);
        peer->link->close();
        peer->link->deleteLater();
    }
    if (peers_.isEmpty())
        timer_.stop();
    emit ended(id, reason);
}
void RemotePeers::revoke(const QString& device) {
    for (const auto& id : peers_.keys())
        if (peers_.value(id)->device == device)
            close(id, "device_revoked");
}
void RemotePeers::retainRelay(const QHash<QString, int>& activeDevices) {
    for (const auto& id : peers_.keys()) {
        const auto peer = peers_.value(id);
        if (!peer->relay)
            continue;
        const auto found = activeDevices.constFind(peer->device);
        if (found == activeDevices.cend())
            close(id, "device_revoked");
        else if (found.value() != peer->version)
            close(id, "key_changed");
    }
}
void RemotePeers::closeRelay(const QString& device) { close(relayId(device), "pin_changed"); }
void RemotePeers::closeRelay() {
    for (const auto& id : peers_.keys())
        if (peers_.value(id)->relay)
            close(id, "relay_closed");
}
void RemotePeers::closeAll() {
    for (const auto& id : peers_.keys())
        close(id, "host_closed");
}
} // namespace faifocode::daemon::transport
