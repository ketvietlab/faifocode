#include "providers/ClaudePair.h"

namespace faifocode::daemon {
namespace {

const QString claude = QStringLiteral("claude");

} // namespace

bool ClaudePair::enabled() const { return manager_ && manager_->enabled(claude); }

downloads::ToolStatus ClaudePair::status() const {
    return manager_ ? manager_->status(claude) : downloads::ToolStatus{};
}

void ClaudePair::prepare(const bool bundled, std::function<void(const QString&)> done) {
    release();
    if (!enabled()) {
        done({});
        return;
    }
    manager_->acquire(
        claude,
        [this, bundled, done = std::move(done), alive = std::weak_ptr<quint64>(request_),
         request = *request_](const downloads::CopyUse& use) {
            const auto current = alive.lock();
            if (!current || *current != request)
                return; // Stopped since: dropping `use` gives its lease back.
            if (use.outcome.ok())
                use_ = use;
            done(use.outcome.ok() || bundled ? QString() : use.outcome.message);
        },
        !bundled);
}

void ClaudePair::checkBeforeTurn(std::function<void(const QString&)> done) {
    if (!manager_ || use_.directory.isEmpty()) {
        done({});
        return;
    }
    manager_->check(claude, use_, [done = std::move(done)](const downloads::Outcome& outcome) {
        done(outcome.ok() ? QString()
                          : QStringLiteral("The downloaded Claude failed its check and is being "
                                           "installed again: %1")
                                .arg(outcome.message));
    });
}

bool ClaudePair::stale() const {
    return enabled() && manager_->selectedDirectory(claude) != use_.directory;
}

QProcessEnvironment ClaudePair::environment(QProcessEnvironment base) const {
    base.remove(QStringLiteral("FAIFOCODE_CLAUDE_PAIR"));
    base.remove(QStringLiteral("FAIFOCODE_CLAUDE_EXECUTABLE"));
    if (use_.directory.isEmpty())
        return base;
    base.insert(QStringLiteral("FAIFOCODE_CLAUDE_PAIR"), use_.directory);
    base.insert(QStringLiteral("FAIFOCODE_CLAUDE_EXECUTABLE"), use_.executable);
    // The downloaded copy changes only through the list.
    base.insert(QStringLiteral("DISABLE_AUTOUPDATER"), QStringLiteral("1"));
    base.insert(QStringLiteral("DISABLE_UPDATES"), QStringLiteral("1"));
    return base;
}

} // namespace faifocode::daemon
