#include "runtime/ManagedTaskRuntime.h"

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
            if (result.value("merge_state") == "CLEAN" &&
                (checks.value("succeeded").toInt() > 0 || checks.value("other").toInt() > 0))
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

void ManagedTaskRuntime::setGitHubMonitor(GitHubMonitor monitor) {
    githubMonitor_ = std::move(monitor);
    githubReaders_.setMaxThreadCount(2);
}

void ManagedTaskRuntime::startGitHub(const QString& id) {
    const auto live = live_.value(id);
    if (!live || !githubMonitor_.read)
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
    if (live->execution.contains("pull_request") && githubMonitor_.watch) {
        githubMonitor_.watch(id, live->execution, [this, id] {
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
        auto result = live->execution;
        result.remove("cwd");
        result.insert("outcome", reason);
        finishGitHub(id, {.state = reason,
                          .reason = reason,
                          .cleanupConfirmed = true,
                          .neverLaunched = true,
                          .result = result});
        return;
    }
    if (now < watch.nextRead || live->record.value("state") != "running")
        return;
    watch.lastRead = now;
    watch.woken = false;
    watch.reading = true;
    githubReaders_.start([this, id, execution = live->execution, cancel = watch.cancelled,
                          read = githubMonitor_.read] {
        const auto result = read(execution, cancel.get());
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
    if (githubMonitor_.unwatch)
        githubMonitor_.unwatch(id);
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
        if (githubMonitor_.unwatch)
            githubMonitor_.unwatch(it.key());
    }
    githubReaders_.clear();
    githubReaders_.waitForDone();
}

} // namespace faifocode::daemon
