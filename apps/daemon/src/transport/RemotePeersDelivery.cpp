// How RemotePeers shares a link between its subscriptions. In one tick the subscriptions that are
// up to date and have new events go first, then those still catching up; within each group the
// one read longest ago goes first. A subscription with nothing new is not read. Every page fits
// one message, so pages travel in order on the events channel beside a transfer on bulk.
#include "transport/RemotePeers.h"
#include <QJsonDocument>
#include <algorithm>

namespace faifocode::daemon::transport {
namespace {
// Room left in a message for the frame around the events and, on the socket, its envelope.
constexpr qsizetype envelopeRoom = 1024;
constexpr qsizetype pageBudget = FrameCodec::messageLimit - envelopeRoom;
// What one link reads in one tick. New events have the larger share: sixteen conversations with
// one full message each go within two ticks.
constexpr qsizetype liveBudget = 512 * 1024;
constexpr qsizetype catchUpBudget = 256 * 1024;
constexpr int tickReads = 32;
// Of a paced link's budget, catching up leaves this much for new events.
constexpr qsizetype liveReserve = 32 * 1024;
constexpr qsizetype smallestCatchUp = 8 * 1024;
} // namespace

void RemotePeers::deliver(const QString& id, const std::shared_ptr<Peer>& peer) {
    // Never read the journal while the transport still holds what was read before.
    if (peer->queue.pending(Channel::Control) || peer->queue.pending(Channel::Events))
        return;
    QStringList live, behind;
    for (auto it = peer->subscriptions.cbegin(); it != peer->subscriptions.cend(); ++it) {
        if (!it->live)
            behind.append(it.key());
        else if (it->dirty)
            live.append(it.key());
    }
    const auto longestWaiting = [&peer](const QString& left, const QString& right) {
        return peer->subscriptions.value(left).served < peer->subscriptions.value(right).served;
    };
    std::sort(live.begin(), live.end(), longestWaiting);
    std::sort(behind.begin(), behind.end(), longestWaiting);

    qsizetype spent = 0;
    int reads = 0;
    const auto spentOut = [&](qsizetype budget) { return spent >= budget || reads >= tickReads; };
    for (const auto& session : std::as_const(live)) {
        if (spentOut(liveBudget))
            break;
        ++reads;
        if (publish(id, peer, session, false, spent) == Step::Stop)
            return;
    }
    // Catching up gets one page each tick even after a full round of new events, then shares
    // what is left in turns.
    bool first = true;
    while (!behind.isEmpty()) {
        for (auto session = behind.begin(); session != behind.end();) {
            if (!first && spentOut(catchUpBudget))
                return;
            first = false;
            ++reads;
            const auto step = publish(id, peer, *session, true, spent);
            if (step == Step::Stop)
                return;
            session = step == Step::Done ? behind.erase(session) : session + 1;
        }
    }
}

RemotePeers::Step RemotePeers::publish(const QString& id, const std::shared_ptr<Peer>& peer,
                                       const QString& session, bool catchingUp, qsizetype& spent) {
    auto sub = peer->subscriptions.find(session);
    if (sub == peer->subscriptions.end() || !peer->link)
        return Step::Done;
    const auto bulkBusy = [&peer] {
        return peer->queue.pending(Channel::Bulk) || peer->link->buffered(Channel::Bulk) != 0;
    };
    if (sub->transfer && bulkBusy())
        return Step::Done;
    sub->transfer = false;
    const bool paced = peer->link->paced();
    qsizetype budget = pageBudget;
    if (paced) {
        const auto room = peer->link->allowance() - envelopeRoom - (catchingUp ? liveReserve : 0);
        if (room <= 0 || (catchingUp && room < smallestCatchUp))
            return Step::Stop;
        budget = std::min(budget, room);
    }
    sub->dirty = false;
    auto page = reader_(session, sub->generation, sub->cursor, budget);
    const auto stillOpen = [this, &id, &peer] {
        return peers_.value(id) == peer ? Step::Done : Step::Stop;
    };
    if (page.reset) {
        peer->subscriptions.erase(sub);
        send(id, {{"type", "session.reset"},
                  {"sessionId", session},
                  {"sessionGeneration", page.generation}});
        return stillOpen();
    }
    qsizetype size = 0;
    qsizetype count = 0;
    for (const auto& event : std::as_const(page.events)) {
        const auto bytes =
            QJsonDocument(event.toObject()).toJson(QJsonDocument::Compact).size() + 1;
        if (count > 0 && size + bytes > budget)
            break;
        size += bytes;
        ++count;
    }
    if (count < page.events.size()) {
        while (page.events.size() > count)
            page.events.removeLast();
        page.nextCursor = page.events.last().toObject().value("cursor").toInteger();
        page.live = false;
    }
    // Read is spent, whether or not it can be sent now.
    spent += size;
    // One event above the message limit.
    const bool oversize = count == 1 && size > pageBudget;
    if (oversize && peer->relay) {
        // The socket cannot carry it: the client resumes after it.
        const auto after = page.events.first().toObject().value("cursor").toInteger();
        peer->subscriptions.erase(sub);
        send(id, {{"type", "gap"}, {"sessionId", session}, {"afterCursor", after}});
        return stillOpen();
    }
    if (page.events.isEmpty() && (sub->live || !page.live))
        return Step::Done;
    if (oversize && bulkBusy()) {
        // One transfer at a time, and the event is not read again while bulk is busy.
        sub->dirty = true;
        sub->transfer = true;
        return Step::Done;
    }
    const QJsonObject body{
        {"events", page.events}, {"nextCursor", page.nextCursor}, {"hasMore", !page.live}};
    QJsonObject frame{
        {"type", "events"}, {"sessionId", session}, {"page", body}, {"live", page.live}};
    if (paced) {
        frame.insert("epoch", peer->epoch);
        if (!peer->link->send(
                {Channel::Events, QJsonDocument(frame).toJson(QJsonDocument::Compact), false})) {
            sub->dirty = true;
            return Step::Stop;
        }
    } else if (!send(id, frame, Channel::Events)) {
        return stillOpen();
    }
    // send() may have changed the subscriptions.
    sub = peer->subscriptions.find(session);
    if (sub == peer->subscriptions.end())
        return stillOpen();
    sub->cursor = page.nextCursor;
    sub->live = page.live;
    sub->transfer = oversize;
    // Only now: a page the link refused keeps its turn, so smaller ones cannot take the budget
    // it is waiting for.
    sub->served = ++peer->served;
    if (peer->queue.pending(Channel::Events))
        return Step::Stop;
    return page.live ? Step::Done : Step::More;
}
} // namespace faifocode::daemon::transport
