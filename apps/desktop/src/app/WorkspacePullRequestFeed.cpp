// SPDX-License-Identifier: MPL-2.0
#include "app/WorkspacePullRequestFeed.h"

#include "DaemonClient.h"
#include "ThisMachine.h"

#include <QJsonArray>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>

namespace faifocode {
namespace {

WorkspacePullRequest::Ci ciState(const QString& value) {
    using Ci = WorkspacePullRequest::Ci;
    if (value == QStringLiteral("passed"))
        return Ci::Passed;
    if (value == QStringLiteral("failed"))
        return Ci::Failed;
    if (value == QStringLiteral("running"))
        return Ci::Running;
    return Ci::Unknown;
}

} // namespace

QList<WorkspacePullRequest> readWorkspacePullRequests(const QJsonArray& rows) {
    static const QRegularExpression sha(QStringLiteral(R"(\A[0-9a-f]{40}\z)"));
    static const QRegularExpression repository(
        QStringLiteral(R"(\A[A-Za-z0-9-]+/[A-Za-z0-9_.-]+\z)"));
    QList<WorkspacePullRequest> result;
    for (const auto& value : rows) {
        const auto row = value.toObject();
        const QString state = row.value(QStringLiteral("state")).toString();
        const auto head = row.value(QStringLiteral("head_commit")).toString();
        const auto repo = row.value(QStringLiteral("repository")).toString();
        const qint64 number = row.value(QStringLiteral("number")).toInteger();
        using State = WorkspacePullRequest::State;
        if (number <= 0 || !repository.match(repo).hasMatch() || !sha.match(head).hasMatch() ||
            (state != QStringLiteral("open") && state != QStringLiteral("merged") &&
             state != QStringLiteral("closed")))
            continue;
        WorkspacePullRequest request{.repository = repo,
                                     .number = number,
                                     .head = head,
                                     .title = row.value(QStringLiteral("title")).toString(),
                                     .state = state == QStringLiteral("open")     ? State::Open
                                              : state == QStringLiteral("merged") ? State::Merged
                                                                                  : State::Closed,
                                     .ci = ciState(row.value(QStringLiteral("ci")).toString()),
                                     .draft = row.value(QStringLiteral("draft")).toBool(),
                                     .commentsKnown = row.contains(QStringLiteral("comment_times")),
                                     .readAt = row.value(QStringLiteral("read_at")).toInteger()};
        if (row.contains(QStringLiteral("conflict")))
            request.conflict = row.value(QStringLiteral("conflict")).toBool();
        if (row.contains(QStringLiteral("review")))
            request.changesRequested = row.value(QStringLiteral("review")).toString() ==
                                       QStringLiteral("changes_requested");
        for (const auto& time : row.value(QStringLiteral("comment_times")).toArray())
            request.commentTimes.append(time.toString());
        for (const auto& task : row.value(QStringLiteral("tasks")).toArray())
            if (task.isString())
                request.tasks.append(task.toString());
        if (request.title.isEmpty())
            request.title = WorkspacePullRequestFeed::tr("Pull request #%1").arg(number);
        result.append(std::move(request));
    }
    return result;
}

WorkspacePullRequestFeed::WorkspacePullRequestFeed(remote::DaemonClient* daemon, QObject* parent,
                                                   const QString& machine)
    : QObject(parent), daemon_(daemon), machine_(machine) {
    auto* timer = new QTimer(this);
    timer->setInterval(30000);
    connect(timer, &QTimer::timeout, this, &WorkspacePullRequestFeed::refresh);
    timer->start();
    if (daemon_.isNull())
        return;
    connect(daemon_, &remote::DaemonClient::readyChanged, this, [this](bool ready) {
        if (!ready) {
            disconnected();
            return;
        }
        ++selection_;
        pending_ = false;
        refresh();
    });
    connect(daemon_, &QObject::destroyed, this, &WorkspacePullRequestFeed::disconnected);
    connect(daemon_, &remote::DaemonClient::noticeReceived, this,
            [this](const QString& type, const QJsonObject& payload) {
                if (type == QStringLiteral("pull_requests.changed") &&
                    payload.value(QStringLiteral("scope")).toString() == kind_ &&
                    payload.value(QStringLiteral("id")).toString() == id_)
                    refresh();
            });
}

bool WorkspacePullRequestFeed::isReady() const { return daemon_ && daemon_->isReady(); }

void WorkspacePullRequestFeed::disconnected() {
    ++selection_;
    pending_ = false;
    if (id_.isEmpty())
        return;
    auto offline = snapshot_;
    offline.freshness = offline.rows.isEmpty() ? WorkspacePullRequests::Freshness::Unavailable
                                               : WorkspacePullRequests::Freshness::Stale;
    offline.notice = disconnectedNotice();
    publish(std::move(offline));
}

QString WorkspacePullRequestFeed::disconnectedNotice() const {
    return machine_.isEmpty() ? QString{} : tr("%1 is not connected.").arg(machine_);
}

QString WorkspacePullRequestFeed::reasonNotice(const QString& reason) const {
    const QString where = machine_.isEmpty() ? remote::thisMachineName() : machine_;
    if (reason == QStringLiteral("gh_missing"))
        return tr("GitHub CLI (gh) is not installed on %1. Install it there, then run "
                  "“gh auth login” in a terminal on %1.")
            .arg(where);
    if (reason == QStringLiteral("gh_signed_out"))
        return tr("GitHub CLI (gh) is not signed in on %1. Run “gh auth login” in a terminal on "
                  "%1.")
            .arg(where);
    return {};
}

void WorkspacePullRequestFeed::select(const QString& kind, const QString& id, const QString& label,
                                      const QString& checkout) {
    if (kind_ == kind && id_ == id && checkout_ == checkout) {
        if (snapshot_.label != label) {
            auto renamed = snapshot_;
            renamed.label = label;
            publish(std::move(renamed));
        }
        if (snapshot_.freshness == WorkspacePullRequests::Freshness::Unavailable)
            refresh();
        return;
    }
    kind_ = kind;
    id_ = id;
    checkout_ = checkout;
    ++selection_;
    pending_ = false;
    publish({.scope = kind + u':' + id,
             .label = label,
             .freshness = isReady() && !id.isEmpty()
                              ? WorkspacePullRequests::Freshness::Loading
                              : WorkspacePullRequests::Freshness::Unavailable,
             .notice = isReady() || id.isEmpty() ? QString{} : disconnectedNotice()});
    refresh();
}

void WorkspacePullRequestFeed::refresh() {
    if (id_.isEmpty() || pending_ || !isReady())
        return;
    pending_ = true;
    daemon_->call(QStringLiteral("pull_requests.get"),
                  {{QStringLiteral("scope"), kind_}, {QStringLiteral("id"), id_}}, {}, 0,
                  [guard = QPointer(this), selection = selection_](const QJsonObject& reply,
                                                                   const QString& error) {
                      if (!guard || guard->selection_ != selection)
                          return;
                      guard->pending_ = false;
                      auto latest = guard->snapshot_;
                      using Freshness = WorkspacePullRequests::Freshness;
                      if (!error.isEmpty()) {
                          latest.freshness =
                              latest.rows.isEmpty() ? Freshness::Unavailable : Freshness::Stale;
                          const bool old = reply.value(QStringLiteral("error_code")).toString() ==
                                           QStringLiteral("unknown_operation");
                          latest.notice = old && !guard->machine_.isEmpty()
                                              ? tr("Update FaifoEngine on this machine.")
                                              : QString{};
                      } else {
                          latest.notice =
                              guard->reasonNotice(reply.value(QStringLiteral("reason")).toString());
                          latest.rows = readWorkspacePullRequests(
                              reply.value(QStringLiteral("rows")).toArray());
                          // The pane does not say when a row was read: the same row read again
                          // is no change to show.
                          for (auto& row : latest.rows)
                              row.readAt = 0;
                          const QString state = reply.value(QStringLiteral("freshness")).toString();
                          latest.freshness =
                              state == QStringLiteral("current")   ? Freshness::Current
                              : state == QStringLiteral("loading") ? Freshness::Loading
                              : state == QStringLiteral("stale")   ? Freshness::Stale
                                                                   : Freshness::Unavailable;
                          // Only the review, a conflict or comments are missing, and the pane
                          // shows none of them.
                          if (reply.value(QStringLiteral("checks_verified")).toBool())
                              latest.freshness = Freshness::Current;
                      }
                      guard->publish(std::move(latest));
                      if (guard)
                          emit guard->answered();
                  });
}

void WorkspacePullRequestFeed::publish(WorkspacePullRequests snapshot) {
    if (snapshot != snapshot_) {
        snapshot_ = std::move(snapshot);
        emit changed();
    }
}

} // namespace faifocode
