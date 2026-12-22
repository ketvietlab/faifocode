// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionPullRequests.h"

#include "app/WorkspacePullRequestFeed.h"

#include <QPointer>
#include <QTimer>

#include <algorithm>

namespace faifocode::attention {

namespace {

// The rows after an answer. A snapshot has `rows`, also when it has none to show: what it leaves
// out is gone, unless it names it as `unanswered`. The Engine may have started after `before` was
// read and then knows less: a row it read without the review, the conflict or the comments keeps
// the ones known here. Rows of a commit the checkout has left are dropped in any case.
QList<WorkspacePullRequest> settled(const QList<WorkspacePullRequest>& before,
                                    const QJsonObject& reply, const bool current) {
    auto rows = readWorkspacePullRequests(reply.value(QStringLiteral("rows")).toArray());
    for (auto& row : rows)
        for (const auto& known : before)
            if (pullRequestKey(known) == pullRequestKey(row))
                fillUnread(row, known);
    if (current)
        return rows;
    const auto names = [](const QString& repository, const qint64 number) {
        return [&repository, number](const WorkspacePullRequest& row) {
            return row.number == number &&
                   row.repository.compare(repository, Qt::CaseInsensitive) == 0;
        };
    };
    const QString head = reply.value(QStringLiteral("head_commit")).toString();
    const auto unanswered = reply.value(QStringLiteral("unanswered"));
    // An older Engine names nothing: its empty stale answer may be one that read nothing.
    const bool keepsAll =
        !reply.contains(QStringLiteral("rows")) || (!unanswered.isArray() && rows.isEmpty());
    const auto links = unanswered.toArray();
    auto result = rows;
    for (const auto& row : before) {
        if ((!head.isEmpty() && row.head != head) ||
            std::ranges::any_of(rows, names(row.repository, row.number)))
            continue;
        const bool unread = std::any_of(links.cbegin(), links.cend(), [&](const auto& value) {
            const auto link = value.toObject();
            const QString repository = link.value(QStringLiteral("repository")).toString();
            return names(repository, link.value(QStringLiteral("number")).toInteger())(row);
        });
        if (keepsAll || unread)
            result.append(row);
    }
    return result;
}

} // namespace

PullRequestTracker::PullRequestTracker(QObject* parent)
    : QObject(parent), timer_(new QTimer(this)) {
    clock_.start();
    timer_->setInterval(kStepMs);
    connect(timer_, &QTimer::timeout, this, &PullRequestTracker::step);
}

qint64 PullRequestTracker::now() const { return now_ ? now_() : clock_.elapsed(); }

void PullRequestTracker::setReady(const bool ready) {
    if (ready_ == ready)
        return;
    ready_ = ready;
    bool different = false;
    for (Followed& followed : followed_) {
        // An answer on its way belongs to the connection that is gone.
        followed.request = ++nextRequest_;
        followed.pending = false;
        followed.due = 0;
        different = different || (!ready && !followed.stale && !followed.rows.isEmpty());
        followed.stale = followed.stale || !ready;
    }
    if (ready && !followed_.isEmpty()) {
        timer_->start();
        step();
    } else {
        timer_->stop();
    }
    if (different)
        emit changed();
}

void PullRequestTracker::follow(const QList<FollowedScope>& scopes) {
    QList<Followed> next;
    next.reserve(scopes.size());
    bool different = false;
    for (const FollowedScope& scope : scopes) {
        const auto known =
            std::find_if(followed_.cbegin(), followed_.cend(), [&scope](const Followed& followed) {
                return followed.scope.key == scope.key;
            });
        if (known == followed_.cend()) {
            next.append({.scope = scope});
        } else {
            next.append(*known);
            next.last().scope = scope;
        }
    }
    for (const Followed& old : std::as_const(followed_))
        different = different || (!old.rows.isEmpty() &&
                                  std::none_of(next.cbegin(), next.cend(), [&old](const auto& now) {
                                      return now.scope.key == old.scope.key;
                                  }));
    const bool started = followed_.isEmpty() && !next.isEmpty();
    followed_ = std::move(next);
    if (followed_.isEmpty())
        timer_->stop();
    else if (ready_ && !timer_->isActive())
        timer_->start();
    if (started)
        step();
    if (different)
        emit changed();
}

void PullRequestTracker::noteChanged(const QString& kind, const QString& id) {
    if (!ready_)
        return;
    for (Followed& followed : followed_)
        if (followed.scope.kind == kind && followed.scope.id == id) {
            ask(followed);
            return;
        }
}

QList<PullRequestScope> PullRequestTracker::scopes() const {
    QList<PullRequestScope> result;
    for (const Followed& followed : followed_)
        if (!followed.rows.isEmpty())
            result.append({.teamId = followed.scope.kind == QStringLiteral("team")
                                         ? followed.scope.id
                                         : QString{},
                           .checkout = followed.scope.checkout,
                           .rows = followed.rows,
                           .stale = followed.stale});
    return result;
}

void PullRequestTracker::step() {
    if (!ready_)
        return;
    Followed* overdue = nullptr;
    for (Followed& followed : followed_)
        if (!followed.pending && followed.due <= now() &&
            (overdue == nullptr || followed.due < overdue->due))
            overdue = &followed;
    if (overdue != nullptr)
        ask(*overdue);
}

void PullRequestTracker::ask(Followed& followed) {
    if (!call_)
        return;
    followed.request = ++nextRequest_;
    followed.pending = true;
    const FollowedScope scope = followed.scope;
    call_(scope.kind, scope.id,
          [guard = QPointer(this), key = scope.key,
           request = followed.request](const QJsonObject& reply, const QString& error) {
              if (guard)
                  guard->accept(key, request, reply, error);
          });
}

void PullRequestTracker::accept(const QString& key, const quint64 request, const QJsonObject& reply,
                                const QString& error) {
    const auto followed =
        std::find_if(followed_.begin(), followed_.end(),
                     [&key](const Followed& candidate) { return candidate.scope.key == key; });
    // A later question was asked since: an answer read before it may describe an older commit.
    if (followed == followed_.end() || followed->request != request)
        return;
    followed->pending = false;
    const QString freshness = reply.value(QStringLiteral("freshness")).toString();
    const QList<WorkspacePullRequest> before = followed->rows;
    const bool wasStale = followed->stale;
    const bool loading = error.isEmpty() && freshness == QStringLiteral("loading");
    const bool current = error.isEmpty() && freshness == QStringLiteral("current");
    if (error.isEmpty())
        followed->rows = settled(before, reply, current);
    if (!loading)
        followed->stale = !current;
    followed->due = now() + (loading                                          ? kLoadingMs
                             : followed->scope.kind == QStringLiteral("team") ? kTeamMs
                                                                              : kCheckoutMs);
    if (before != followed->rows || (wasStale != followed->stale && !followed->rows.isEmpty()))
        emit changed();
}

} // namespace faifocode::attention
