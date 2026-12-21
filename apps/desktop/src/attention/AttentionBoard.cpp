// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionBoard.h"

#include "DaemonClient.h"
#include "attention/AttentionPullRequests.h"

#include <QCoreApplication>

#include <algorithm>

namespace faifocode::attention {

const QString Board::kLocalMachine = QStringLiteral("local");

Board& Board::instance() {
    // It has a timer, so it goes with the application rather than after it.
    static QPointer<Board> board;
    if (board == nullptr)
        board = new Board(QCoreApplication::instance());
    return *board;
}

Board::Board(QObject* parent) : QObject(parent), tracker_(new PullRequestTracker(this)) {
    connect(tracker_, &PullRequestTracker::changed, this, [this] {
        for (const PullRequestScope& scope : tracker_->scopes())
            for (const WorkspacePullRequest& request : scope.rows)
                if (request.commentsKnown)
                    memory_.meetComments(pullRequestKey(request), request.commentTimes);
        for (Reported& reported : reported_)
            if (reported.machine.id == kLocalMachine)
                rebuild(reported);
        announce();
    });
}

Board::~Board() = default;

void Board::publish(QObject* owner, const Source& source, Opener opener) {
    if (owner == nullptr || source.machineId.isEmpty())
        return;
    auto found = std::find_if(reported_.begin(), reported_.end(), [&source](const Reported& known) {
        return known.machine.id == source.machineId;
    });
    const bool first = found == reported_.end();
    if (first) {
        const bool local = source.machineId == kLocalMachine;
        found = reported_.insert(local ? reported_.begin() : reported_.end(), Reported{});
        found->machine.id = source.machineId;
    }
    found->windows.removeIf(
        [owner](const auto& window) { return window.first == nullptr || window.first == owner; });
    found->windows.prepend({owner, std::move(opener)});
    found->machine.name = source.machineName;
    found->machine.online = true;
    found->machine.verifiedAt = {};
    if (first || found->source != source) {
        found->source = source;
        if (source.machineId == kLocalMachine)
            tracker_->follow(followedScopes(source));
        // Following may have dropped a scope and rebuilt the list already.
        rebuild(*found);
    }
    announce();
}

void Board::setOffline(QObject* owner, const QString& machineId) {
    for (Reported& reported : reported_) {
        if (reported.machine.id != machineId || !reported.machine.online ||
            reported.windows.constFirst().first != owner)
            continue;
        reported.machine.online = false;
        reported.machine.verifiedAt = QDateTime::currentDateTime();
    }
    announce();
}

void Board::forget(QObject* owner, const QString& machineId) {
    for (Reported& reported : reported_) {
        if (!machineId.isEmpty() && reported.machine.id != machineId)
            continue;
        reported.windows.removeIf([owner](const auto& window) {
            return window.first == nullptr || window.first == owner;
        });
    }
    reported_.removeIf([](const Reported& reported) { return reported.windows.isEmpty(); });
    if (std::none_of(reported_.cbegin(), reported_.cend(),
                     [](const auto& reported) { return reported.machine.id == kLocalMachine; }))
        tracker_->follow({});
    announce();
}

void Board::followPullRequests(remote::DaemonClient* daemon) {
    if (daemon == nullptr || daemon_ != nullptr)
        return;
    daemon_ = daemon;
    tracker_->setCall(
        [this](const QString& kind, const QString& id, PullRequestTracker::Reply reply) {
            if (daemon_)
                daemon_->call(QStringLiteral("pull_requests.get"),
                              {{QStringLiteral("scope"), kind}, {QStringLiteral("id"), id}}, {}, 0,
                              std::move(reply));
            else
                reply({}, QStringLiteral("disconnected"));
        });
    connect(daemon, &remote::DaemonClient::readyChanged, tracker_, &PullRequestTracker::setReady);
    connect(daemon, &remote::DaemonClient::noticeReceived, tracker_,
            [this](const QString& type, const QJsonObject& payload) {
                if (type == QStringLiteral("pull_requests.changed"))
                    tracker_->noteChanged(payload.value(QStringLiteral("scope")).toString(),
                                          payload.value(QStringLiteral("id")).toString());
            });
    connect(daemon, &QObject::destroyed, tracker_, [this] { tracker_->setReady(false); });
    tracker_->setReady(daemon->isReady());
}

void Board::rebuild(Reported& reported) {
    reported.entries = project(reported.source,
                               reported.machine.id == kLocalMachine ? tracker_->scopes()
                                                                    : QList<PullRequestScope>{},
                               memory_);
}

void Board::announce() {
    auto entriesNow = entries();
    auto machinesNow = machines();
    if (entriesNow == announcedEntries_ && machinesNow == announcedMachines_)
        return;
    announcedEntries_ = std::move(entriesNow);
    announcedMachines_ = std::move(machinesNow);
    emit changed();
}

QList<Entry> Board::entries() const {
    QList<Entry> all;
    for (const Reported& reported : reported_)
        all += reported.entries;
    std::stable_sort(all.begin(), all.end(), [](const Entry& a, const Entry& b) {
        return a.group() != b.group() ? a.group() < b.group() : a.at() > b.at();
    });
    return all;
}

QList<Board::Machine> Board::machines() const {
    QList<Machine> all;
    for (const Reported& reported : reported_)
        all.append(reported.machine);
    return all;
}

bool Board::isOnline(const QString& machineId) const {
    return std::any_of(reported_.cbegin(), reported_.cend(), [&machineId](const Reported& known) {
        return known.machine.id == machineId && known.machine.online;
    });
}

Counts Board::total() const {
    Counts counts;
    for (const Reported& reported : reported_)
        for (const Entry& entry : reported.entries)
            counts.add(entry.group());
    return counts;
}

QHash<QString, Counts> Board::repositoryCounts(const QString& machineId) const {
    QHash<QString, Counts> counts;
    for (const Reported& reported : reported_)
        if (reported.machine.id == machineId)
            for (const Entry& entry : reported.entries)
                counts[entry.repository].add(entry.group());
    return counts;
}

const Entry* Board::entry(const QString& key) const {
    for (const Reported& reported : reported_)
        for (const Entry& entry : reported.entries)
            if (entry.key == key)
                return &entry;
    return nullptr;
}

bool Board::open(const QString& entryKey, const QString& factId, const QString& sessionId,
                 QObject* preferred) {
    const Entry* found = entry(entryKey);
    if (found == nullptr)
        return false;
    // Copied: opening may refresh the sidebar and with it this list.
    Destination destination{.entry = *found, .fact = found->primary(), .sessionId = sessionId};
    if (destination.sessionId.isEmpty())
        destination.sessionId = found->sessionId;
    for (const Fact& fact : found->facts)
        if (fact.id == factId)
            destination.fact = fact;
    Opener opener;
    for (const Reported& reported : reported_) {
        if (reported.machine.id != found->machineId)
            continue;
        for (const auto& [window, open] : reported.windows)
            if (window != nullptr && open && (!opener || window == preferred))
                opener = open;
    }
    if (!opener)
        return false;
    if (destination.fact.kind == Kind::PullRequest) {
        bool read = false;
        for (const PullRequestScope& scope : tracker_->scopes())
            for (const WorkspacePullRequest& request : scope.rows)
                if (pullRequestKey(request) == destination.fact.reference)
                    read = memory_.readComments(destination.fact.reference, request.commentTimes) ||
                           read;
        if (read)
            for (Reported& reported : reported_)
                if (reported.machine.id == kLocalMachine)
                    rebuild(reported);
    }
    opener(destination);
    announce();
    return true;
}

void Board::dismiss(const QString& entryKey, const QString& factId) {
    const Entry* found = entry(entryKey);
    if (found == nullptr)
        return;
    const auto fact = std::find_if(found->facts.cbegin(), found->facts.cend(),
                                   [&factId](const Fact& known) { return known.id == factId; });
    if (fact == found->facts.cend() || !fact->dismissible ||
        !memory_.dismiss(entryKey + u'/' + factId))
        return;
    for (Reported& reported : reported_)
        if (reported.machine.id == found->machineId) {
            rebuild(reported);
            break;
        }
    announce();
}

void Board::resetForTesting() {
    reported_.clear();
    memory_ = Memory();
    tracker_->follow({});
    if (daemon_)
        disconnect(daemon_, nullptr, tracker_, nullptr);
    daemon_.clear();
    tracker_->setReady(false);
    announce();
}

} // namespace faifocode::attention
