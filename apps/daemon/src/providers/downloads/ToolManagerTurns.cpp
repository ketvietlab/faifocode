// Turns that need a copy: acquire() and the ones waiting for a download.
#include "providers/downloads/ToolManager.h"

#include "providers/downloads/ToolManagerState.h"

#include <QDir>

namespace faifocode::daemon::downloads {

QString ToolManager::selectedDirectory(const QString& agent) const {
    if (!enabled(agent))
        return {};
    return store_.absolute(select(agent, store_.state(agent)).copy);
}

void ToolManager::check(const QString& agent, const CopyUse& use,
                        std::function<void(const Outcome&)> done) {
    const Copy copy{QDir(store_.root()).relativeFilePath(use.directory), use.version,
                    use.packageVersion};
    const Layout layout = layoutFor(agent, copy);
    verifyAsync(
        use.directory, layout, [this, agent, copy, done = std::move(done)](const Outcome& outcome) {
            if (!outcome.ok()) {
                qWarning("agent tools: %s: %s", qPrintable(agent), qPrintable(outcome.message));
                takeOutOfUse(agent, copy);
                if (store_.state(agent).consented)
                    begin(agent);
                emit changed(agent);
            }
            done(outcome);
        });
}

void ToolManager::acquire(const QString& agent, Acquired done, const bool wait) {
    auto waiter = std::make_shared<Waiter>();
    waiter->agent = agent;
    waiter->done = std::move(done);
    waiter->wait = wait;
    waiters_.append(waiter);
    QTimer::singleShot(0, this, [this, waiter] { serveWaiter(waiter); });
}

void ToolManager::serveWaiter(const std::shared_ptr<Waiter>& waiter) {
    if (waiter->answered)
        return;
    const QString agent = waiter->agent;
    const auto answer = [this, waiter](const CopyUse& use) {
        if (waiter->answered)
            return;
        waiter->answered = true;
        waiters_.removeOne(waiter);
        const Acquired done = std::move(waiter->done);
        done(use);
    };
    const auto fail = [answer](const Outcome& outcome) {
        CopyUse use;
        use.outcome = outcome;
        answer(use);
    };
    if (!enabled(agent)) {
        fail({Failure::NotEnabled, QStringLiteral("downloads are off for %1").arg(agent)});
        return;
    }
    const AgentState state = store_.state(agent);
    const Selected selected = select(agent, state);
    const bool blocked =
        !state.failedVersion.isEmpty() && state.failedVersion == target(agent).version;
    if (selected.copy.isValid()) {
        const auto lease = store_.lease(selected.copy);
        const QString directory = store_.absolute(selected.copy);
        verifyAsync(
            directory, selected.layout,
            [this, waiter, answer, agent, selected, lease, directory,
             blocked](const Outcome& outcome) {
                if (!outcome.ok()) {
                    qWarning("agent tools: %s: %s", qPrintable(agent), qPrintable(outcome.message));
                    // Installed again beside it; the next round waits for that.
                    takeOutOfUse(agent, selected.copy);
                    emit changed(agent);
                    serveWaiter(waiter);
                    return;
                }
                CopyUse use;
                use.directory = directory;
                use.executable = QDir(directory).filePath(selected.layout.executable());
                use.version = selected.copy.version;
                use.packageVersion = selected.copy.packageVersion;
                use.lease = lease;
                // Turns run on the listed older copy while the new one downloads.
                if (!blocked && wanted(agent, store_.state(agent)) && !retries_.contains(agent))
                    begin(agent);
                answer(use);
            });
        return;
    }
    if (!state.consented) {
        fail({Failure::NoConsent,
              QStringLiteral("%1 is not installed on this machine; run `faifoctl tools install "
                             "%1` or install it from the desktop app")
                  .arg(agent)});
        return;
    }
    if (blocked) {
        fail({failureFromCode(state.failure), state.failureMessage});
        return;
    }
    if (options_.missingRequirement) {
        const QString missing = options_.missingRequirement(agent);
        if (!missing.isEmpty()) {
            fail({Failure::Node, missing});
            return;
        }
    }
    if (!waiter->wait) {
        begin(agent);
        fail({Failure::Network, QStringLiteral("%1 has no downloaded copy yet").arg(agent)});
        return;
    }
    if (!waiter->deadline) {
        waiter->deadline = std::make_unique<QTimer>();
        waiter->deadline->setSingleShot(true);
        // The download goes on; only the turn gives up.
        connect(waiter->deadline.get(), &QTimer::timeout, this, [fail, agent] {
            fail(
                {Failure::Network,
                 QStringLiteral("%1 is still downloading; try again when it is ready").arg(agent)});
        });
        waiter->deadline->start(options_.turnWaitMs);
    }
    begin(agent);
}

void ToolManager::resolveWaiters(const QString& agent, const Outcome& outcome) {
    const QList<std::shared_ptr<Waiter>> waiting = waiters_;
    for (const auto& waiter : waiting) {
        // A waiter without a deadline still checks a copy and answers by itself.
        if (waiter->agent != agent || waiter->answered || !waiter->deadline)
            continue;
        if (outcome.ok()) {
            serveWaiter(waiter);
            continue;
        }
        waiter->answered = true;
        waiters_.removeOne(waiter);
        CopyUse use;
        use.outcome = outcome;
        const Acquired done = std::move(waiter->done);
        QTimer::singleShot(0, this, [done, use] { done(use); });
    }
}

} // namespace faifocode::daemon::downloads
