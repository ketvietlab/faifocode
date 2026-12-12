#include "runtime/TeamPullRequestStreams.h"
#include "runtime/TeamPullRequests.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTimer>

#include <algorithm>

namespace faifocode::daemon {
namespace {
constexpr int maxStreams = 4;
constexpr int maxEventBytes = 64 * 1024;
constexpr int maxSeen = 256;
constexpr qint64 retryUnavailable = 30 * 60 * 1000;
const QStringList eventTypes{
    QStringLiteral("com.github.pull_request.check_suite.status.changed.v1"),
    QStringLiteral("com.github.pull_request.head.changed.v1"),
    QStringLiteral("com.github.pull_request.state.changed.v1")};
} // namespace

TeamPullRequestStreams::TeamPullRequestStreams(Wake wake, QObject* parent, QString program)
    : QObject(parent), wake_(std::move(wake)), program_(std::move(program)) {
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &TeamPullRequestStreams::refresh);
    timer->start(1000);
}

TeamPullRequestStreams::~TeamPullRequestStreams() {
    for (auto& subscription : subscriptions_)
        close(subscription);
}

QString TeamPullRequestStreams::route(const QString& url) {
    static const QRegularExpression pattern(
        QStringLiteral(R"(\Ahttps://github\.com/[a-z0-9_.-]+/[a-z0-9_.-]+/pull/[1-9][0-9]*\z)"),
        QRegularExpression::CaseInsensitiveOption);
    return pattern.match(url).hasMatch() ? url.toLower() : QString{};
}

void TeamPullRequestStreams::watch(const qint64 teamId, const QSet<QString>& routes) {
    if (routes.isEmpty())
        routes_.remove(teamId);
    else
        routes_.insert(teamId, routes);
    refresh();
}

void TeamPullRequestStreams::watchJob(const QString& id, const QString& url,
                                      std::function<void()> wake) {
    const QString pinned = route(url);
    if (!pinned.isEmpty()) {
        jobs_.insert(id, {pinned, std::move(wake)});
        refresh();
    }
}

void TeamPullRequestStreams::unwatchJob(const QString& id) {
    if (jobs_.remove(id))
        refresh();
}

void TeamPullRequestStreams::refresh() {
    QSet<QString> wanted;
    for (const auto& routes : std::as_const(routes_))
        wanted.unite(routes);
    for (const auto& job : std::as_const(jobs_))
        wanted.insert(job.route);
    int running = 0;
    for (auto it = subscriptions_.begin(); it != subscriptions_.end();) {
        if (!wanted.contains(it.key())) {
            close(it.value());
            it = subscriptions_.erase(it);
        } else {
            running += it->process != nullptr;
            ++it;
        }
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (running >= maxStreams || now < unsupportedUntil_ || wanted.isEmpty())
        return;
    if (program_.isEmpty() && team_pull_requests::findGh().isEmpty()) {
        unsupportedUntil_ = now + retryUnavailable;
        return;
    }
    QStringList ordered = wanted.values();
    std::sort(ordered.begin(), ordered.end());
    for (const QString& route : ordered) {
        auto& subscription = subscriptions_[route];
        if (subscription.process || now < subscription.retryAt)
            continue;
        listen(route);
        if (++running >= maxStreams)
            break;
    }
}

void TeamPullRequestStreams::listen(const QString& route) {
    auto& subscription = subscriptions_[route];
    auto* process = new QProcess(this);
    subscription.process = process;
    process->setProcessEnvironment(team_pull_requests::ghEnvironment());
    connect(process, &QProcess::readyReadStandardOutput, this,
            [this, route] { readEvents(route); });
    connect(process, &QProcess::readyReadStandardError, this,
            [this, route] { readDiagnostics(route); });
    connect(process, &QProcess::finished, this, [this, route] {
        readDiagnostics(route);
        readEvents(route);
        disconnected(route);
    });
    connect(process, &QProcess::errorOccurred, this, [this, route](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            disconnected(route);
    });
    process->start(program_.isEmpty() ? team_pull_requests::findGh() : program_,
                   {QStringLiteral("event"), QStringLiteral("listen"), QStringLiteral("--resource"),
                    route, QStringLiteral("--event"), eventTypes.join(u','),
                    QStringLiteral("--follow"), QStringLiteral("--timeout"),
                    QStringLiteral("30m")});
}

void TeamPullRequestStreams::readEvents(const QString& route) {
    auto& subscription = subscriptions_[route];
    subscription.output += subscription.process->readAllStandardOutput();
    // A preview change or an unexpected response falls back to the periodic probe.
    if (subscription.output.size() > maxEventBytes) {
        subscription.output.clear();
        subscription.process->kill();
        return;
    }
    qsizetype end;
    while ((end = subscription.output.indexOf('\n')) >= 0) {
        const auto event = QJsonDocument::fromJson(subscription.output.left(end)).object();
        subscription.output.remove(0, end + 1);
        const QString id = event.value(QStringLiteral("id")).toString();
        if (id.isEmpty() || id.size() > 256 || subscription.seen.contains(id) ||
            !eventTypes.contains(event.value(QStringLiteral("type")).toString()))
            continue;
        if (subscription.seen.size() >= maxSeen)
            subscription.seen.clear();
        subscription.seen.insert(id);
        wake(route);
    }
}

void TeamPullRequestStreams::readDiagnostics(const QString& route) {
    auto& subscription = subscriptions_[route];
    subscription.diagnostics += subscription.process->readAllStandardError();
    qsizetype end;
    while ((end = subscription.diagnostics.indexOf('\n')) >= 0) {
        const QByteArray line = subscription.diagnostics.left(end).trimmed().toLower();
        subscription.diagnostics.remove(0, end + 1);
        if (line == "listening for events." ||
            line == "listening for events on a new subscription.") {
            subscription.attached = true;
            subscription.failures = 0;
            wake(route);
        } else if (line.contains("unknown command")) {
            unsupportedUntil_ = QDateTime::currentMSecsSinceEpoch() + retryUnavailable;
        } else if (line.contains("http 403") || line.contains("http 422") ||
                   line.contains("http 429") || line.contains("rate limit")) {
            subscription.retryAt = QDateTime::currentMSecsSinceEpoch() + retryUnavailable;
        }
    }
    if (subscription.diagnostics.size() > maxEventBytes)
        subscription.diagnostics.clear();
}

void TeamPullRequestStreams::disconnected(const QString& route) {
    auto& subscription = subscriptions_[route];
    const bool attached = subscription.attached;
    close(subscription);
    subscription.failures = std::min(subscription.failures + 1, 8);
    const int delay = (1000 << subscription.failures) + QRandomGenerator::global()->bounded(1000);
    subscription.retryAt =
        std::max(subscription.retryAt, QDateTime::currentMSecsSinceEpoch() + delay);
    if (attached)
        wake(route);
}

void TeamPullRequestStreams::close(Subscription& subscription) {
    if (auto* process = std::exchange(subscription.process, nullptr)) {
        process->disconnect(this);
        if (process->state() != QProcess::NotRunning)
            process->kill();
        process->deleteLater();
    }
    subscription.output.clear();
    subscription.diagnostics.clear();
    subscription.attached = false;
}

void TeamPullRequestStreams::wake(const QString& route) {
    for (auto it = routes_.cbegin(); it != routes_.cend(); ++it)
        if (it->contains(route))
            wake_(it.key(), route);
    for (const auto& job : std::as_const(jobs_))
        if (job.route == route)
            job.wake();
}

} // namespace faifocode::daemon
