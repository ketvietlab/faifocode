#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "workspace/OwnerAtlasBundles.h"

#include <QPointer>

#include <utility>

namespace faifocode::daemon {

// Finding bundles runs Git and listing one hashes up to 64 MiB, so neither holds this thread.
void SessionHost::ownerAtlasCommand(const QString& type, const QJsonObject& payload,
                                    CommandCallback done) {
    const QPointer<SessionHost> host(this);
    const auto roots = journal_->worktreePaths();
    ownerAtlasBundles_.start([host, roots, type, payload, done = std::move(done)] {
        const auto reply = OwnerAtlasBundles::run(roots, type, payload);
        if (host)
            QMetaObject::invokeMethod(
                host.data(),
                [host, done, reply] {
                    if (host)
                        done(reply);
                },
                Qt::QueuedConnection);
    });
}

} // namespace faifocode::daemon
