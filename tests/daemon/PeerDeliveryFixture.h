// A model journal and a fake direct link for the delivery tests. Nothing here needs more of
// RemotePeers than accepting a link and ticking it, and the reader takes whatever arguments
// follow the cursor, so PeerLatencyTest also builds against the previous delivery.
#pragma once

#include "transport/RemotePeers.h"
#include <QDateTime>
#include <QJsonDocument>
#include <type_traits>

namespace faifocode::daemon::transport::test {
struct Journal {
    QHash<QString, QList<qsizetype>> events; // sizes, at cursors 1..n
    QHash<QString, int> reads;
    QSet<QString> reset;
    void add(const QString& session, int count, qsizetype bytes = 40) {
        for (int i = 0; i < count; ++i)
            events[session].append(bytes);
    }
    int totalReads() const {
        int total = 0;
        for (const auto count : reads)
            total += count;
        return total;
    }
    auto reader() {
        return [this](const QString& session, qint64 generation, qint64 cursor, auto... limit) {
            ++reads[session];
            if (reset.contains(session))
                return EventPage{{}, 0, generation + 1, false, true};
            qsizetype budget = 768 * 1024;
            ((budget = std::min<qsizetype>(budget, limit)), ...);
            const auto& all = events[session];
            QJsonArray page;
            qint64 next = cursor;
            qsizetype size = 0;
            while (next < all.size() && page.size() < 100) {
                const QJsonObject event{{"cursor", next + 1},
                                        {"content", QString(all.at(next), QLatin1Char('x'))}};
                size += all.at(next) + 40;
                if (!page.isEmpty() && size > budget)
                    break;
                page.append(event);
                ++next;
            }
            return EventPage{page, next, generation, next >= all.size(), false};
        };
    }
};

// The cursors a client received, per conversation, from `events` frames.
struct Received {
    QHash<QString, QList<qint64>> cursors;
    QHash<QString, int> pages;
    void take(const QJsonObject& frame) {
        if (frame.value("type") != "events")
            return;
        const auto session = frame.value("sessionId").toString();
        ++pages[session];
        for (const auto& event : frame.value("page").toObject().value("events").toArray())
            cursors[session].append(event.toObject().value("cursor").toInteger());
    }
    qint64 last(const QString& session) const {
        const auto all = cursors.value(session);
        return all.isEmpty() ? 0 : all.last();
    }
    // Every event from 1, once and in order.
    bool complete(const QString& session, qint64 head) const {
        const auto all = cursors.value(session);
        if (all.size() != head)
            return false;
        for (qsizetype i = 0; i < all.size(); ++i)
            if (all.at(i) != i + 1)
                return false;
        return true;
    }
};

class Link final : public PeerLink {
  public:
    QList<Packet> sent;
    Received received;
    bool blocked{false};
    bool bulkBlocked{false};
    qsizetype bytes{0};
    bool send(const Packet& packet) override {
        if (blocked || (bulkBlocked && packet.channel == Channel::Bulk))
            return false;
        sent.append(packet);
        bytes += packet.bytes.size();
        if (!packet.binary)
            received.take(QJsonDocument::fromJson(packet.bytes).object());
        return true;
    }
    quint64 buffered(Channel channel) const override {
        return blocked || (bulkBlocked && channel == Channel::Bulk) ? 256 * 1024 : 0;
    }
    void close() override {}
    void frame(const QJsonObject& frame) {
        emit PeerLink::received(Channel::Control,
                                QJsonDocument(frame).toJson(QJsonDocument::Compact), false);
    }
};

inline QJsonObject subscribe(const QString& session, qint64 cursor = 0) {
    return {{"type", "subscribe"},
            {"sessionId", session},
            {"sessionGeneration", 1},
            {"afterCursor", cursor}};
}

inline Link* accept(RemotePeers& peers, const QJsonArray& capabilities = {"session.read"}) {
    const auto now = QDateTime::currentDateTimeUtc();
    const QJsonObject grant{{"connectionId", "one"},
                            {"deviceId", "device"},
                            {"machineId", "machine"},
                            {"workspaceId", "workspace"},
                            {"ownerSubjectId", "owner"},
                            {"credentialEpoch", 1},
                            {"issuedAt", now.toString(Qt::ISODateWithMs)},
                            {"expiresAt", now.addSecs(600).toString(Qt::ISODateWithMs)},
                            {"capabilities", capabilities}};
    auto* link = new Link;
    if (!peers.accept("one", "device", 1, grant, link, 1))
        return nullptr;
    link->frame({{"type", "hello"},
                 {"connectionId", "one"},
                 {"capabilities", QJsonArray{"transport.webrtc/1"}}});
    return link;
}

inline QStringList sessions(int count, const QString& prefix = QStringLiteral("s")) {
    QStringList result;
    for (int i = 0; i < count; ++i)
        result << prefix + QString::number(i);
    return result;
}
} // namespace faifocode::daemon::transport::test
