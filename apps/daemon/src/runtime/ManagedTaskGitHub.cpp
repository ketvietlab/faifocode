#include "runtime/ManagedTaskRuntime.h"
#include "runtime/TeamPullRequestStreams.h"
#include "runtime/TeamPullRequests.h"

#include <QDateTime>

#include <algorithm>

namespace faifocode::daemon {
namespace {
constexpr qint64 pollingMs = 30000;
constexpr qint64 wakeGapMs = 3000;
constexpr int maxReadFailures = 3;

QString outcome(const QJsonObject& result, bool pullRequest) {
    if (pullRequest) {
        if (result.contains("outcome"))
            return result.value("outcome").toString();
        const auto checks = result.value("checks").toObject();
        if (checks.value("pending").toInt() == 0 && checks.value("unknown").toInt() == 0) {
            if (checks.value("failed").toInt() > 0)
                return QStringLiteral("failure");
            if (checks.value("cancelled").toInt() > 0)
                return QStringLiteral("cancelled");
            if (checks.value("succeeded").toInt() > 0 || checks.value("other").toInt() > 0)
                return QStringLiteral("success");
        }
        if (result.value("pr_state") != "open")
            return QStringLiteral("pr_closed");
        return {};
    }
    if (result.value("status") != "completed")
        return {};
    const QString conclusion = result.value("conclusion").toString();
    return conclusion.isEmpty() ? QStringLiteral("unknown_conclusion") : conclusion;
}
} // namespace

void ManagedTaskRuntime::setGitHubMonitor(TeamPullRequestStreams* streams, QString program) {
    githubStreams_ = streams;
    githubProgram_ = std::move(program);
    githubReaders_.setMaxThreadCount(2);
}

void ManagedTaskRuntime::startGitHub(const QString& id) {
    const auto live = live_.value(id);
    if (!live || !githubStreams_)
        return;
    live->github.emplace();
    BackgroundTaskChange state;
    state.state = "running";
    state.handshakeCommitted = true;
    state.executionIdentity = {{"github_monitor", true}};
    if (!apply(id, state)) {
        finishGitHub(id, {.state = "failed",
                          .reason = "handshake_failed",
                          .neverLaunched = true,
                          .result = {{"outcome", "monitor_start_failed"}}});
        return;
    }
    const auto pr = team_pull_requests::jobPullRequest(live->execution);
    if (!pr.isEmpty()) {
        githubStreams_->watchJob(id, pr, [this, id] {
            const auto current = live_.value(id);
            if (!current || !current->github)
                return;
            auto& watch = *current->github;
            watch.woken = true;
            if (watch.failures == 0)
                watch.nextRead = std::min(watch.nextRead, watch.lastRead + wakeGapMs);
        });
    }
    pumpGitHub(id, QDateTime::currentMSecsSinceEpoch());
}

void ManagedTaskRuntime::pumpGitHub(const QString& id, const qint64 now) {
    const auto live = live_.value(id);
    if (!live || !live->github)
        return;
    auto& watch = *live->github;
    if (watch.terminalResult) {
        const auto result = *watch.terminalResult;
        finishGitHub(id, result);
        return;
    }
    if (watch.reading)
        return;
    if (live->record.value("state") == "stopping") {
        const auto reason = live->record.value("terminal_target").toString();
        finishGitHub(id, {.state = reason,
                          .reason = reason,
                          .cleanupConfirmed = true,
                          .neverLaunched = true,
                          .result = {{"outcome", reason}}});
        return;
    }
    if (now < watch.nextRead || live->record.value("state") != "running")
        return;
    watch.lastRead = now;
    watch.woken = false;
    watch.reading = true;
    githubReaders_.start([this, id, execution = live->execution, cancel = watch.cancelled,
                          program = githubProgram_] {
        const auto result = team_pull_requests::readJob(execution, program, cancel.get());
        QMetaObject::invokeMethod(
            this, [this, id, result] { githubRead(id, result); }, Qt::QueuedConnection);
    });
}

void ManagedTaskRuntime::githubRead(const QString& id, const QJsonObject& result) {
    const auto live = live_.value(id);
    if (!live || !live->github)
        return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    auto& watch = *live->github;
    watch.reading = false;
    if (live->record.value("state") == "stopping") {
        pumpGitHub(id, now);
        return;
    }
    if (now >= live->record.value("created_at").toInteger() +
                   live->record.value("timeout_ms").toInteger()) {
        stopTask(id, QStringLiteral("timed_out"));
        return;
    }

    const bool pullRequest = live->execution.contains("pull_request");
    QString resultOutcome;
    if (result.isEmpty()) {
        if (++watch.failures < maxReadFailures) {
            watch.nextRead = now + 5000 * watch.failures;
            return;
        }
        resultOutcome = QStringLiteral("connection_error");
    } else {
        watch.failures = 0;
        if (!pullRequest && !live->execution.contains("attempt"))
            live->execution.insert("attempt", result.value("attempt"));
        resultOutcome = outcome(result, pullRequest);
        if (resultOutcome.isEmpty()) {
            watch.nextRead = now + (watch.woken ? wakeGapMs : pollingMs);
            return;
        }
    }
    auto data = result;
    if (data.isEmpty()) {
        data = live->execution;
        data.remove("cwd");
    }
    data.insert("outcome", resultOutcome);
    const bool success =
        resultOutcome == "success" || resultOutcome == "neutral" || resultOutcome == "skipped";
    finishGitHub(id,
                 {.state = success ? QStringLiteral("completed") : QStringLiteral("failed"),
                  .reason = resultOutcome,
                  .summary = QStringLiteral("GitHub monitoring ended with %1.").arg(resultOutcome),
                  .cleanupConfirmed = true,
                  .neverLaunched = true,
                  .errorCode = success ? QString{} : resultOutcome,
                  .result = data});
}

void ManagedTaskRuntime::finishGitHub(const QString& id, const BackgroundTaskChange& change) {
    if (githubStreams_)
        githubStreams_->unwatchJob(id);
    if (!apply(id, change)) {
        if (const auto live = live_.value(id)) {
            if (!live->github)
                live->github.emplace();
            live->github->terminalResult = change;
        }
    }
}

void ManagedTaskRuntime::shutdownGitHub() {
    for (auto it = live_.cbegin(); it != live_.cend(); ++it) {
        if (!it.value()->github)
            continue;
        it.value()->github->cancelled->store(true);
        if (githubStreams_)
            githubStreams_->unwatchJob(it.key());
    }
    githubReaders_.clear();
    githubReaders_.waitForDone();
}

} // namespace faifocode::daemon
