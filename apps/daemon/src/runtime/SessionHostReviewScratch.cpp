// ADR 0114 §2: a team's reviewer writes builds, checkouts and screenshots of a review round
// in `review-scratch/<session id>` next to the journal. The directory belongs to the round:
// it is removed once no review is in flight for the reviewer and no turn of it runs, so a
// reviewer that left its team, a conversation deleted, or a round that ended leaves nothing.
#include "runtime/SessionHost.h"

#include "teams/TeamCoordinator.h"

#include <QDir>
#include <QFileInfo>
#include <QTimer>

namespace faifocode::daemon {

QString SessionHost::reviewScratchRoot() const {
    return QFileInfo(journal_->databasePath()).dir().filePath(QStringLiteral("review-scratch"));
}

QString SessionHost::reviewScratchDirectory(const QString& sessionId) const {
    return QDir(reviewScratchRoot()).filePath(sessionId);
}

bool SessionHost::reviewScratchInUse(const QString& sessionId) const {
    const auto session = sessions_.constFind(sessionId);
    if (session == sessions_.cend())
        return false;
    // A turn that runs may be the review's own, still writing there after its verdict.
    const QString& state = session->stored.state;
    if (session->startingTurn || state == QLatin1String("starting") ||
        state == QLatin1String("running") || state == QLatin1String("waiting_for_input") ||
        state == QLatin1String("stopping"))
        return true;
    // The team has a review in flight for this reviewer, or asks it again for the same one.
    const teams::Team* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    const teams::ReviewSlot* slot = team ? team->reviewSlot(sessionId) : nullptr;
    return slot && !slot->reviewing.isEmpty();
}

void SessionHost::sweepReviewScratch() {
    const QDir root(reviewScratchRoot());
    if (!root.exists())
        return;
    const auto entries = root.entryInfoList(QDir::Dirs | QDir::Files | QDir::Hidden |
                                            QDir::NoDotAndDotDot | QDir::System);
    for (const QFileInfo& entry : entries) {
        if (reviewScratchInUse(entry.fileName()))
            continue;
        // Not followed: a link the reviewer left is removed, never what it points to.
        if (entry.isDir() && !entry.isSymLink()) {
            if (!QDir(entry.filePath()).removeRecursively())
                qWarning("Unable to remove review scratch %s", qUtf8Printable(entry.filePath()));
        } else {
            QFile::remove(entry.filePath());
        }
    }
}

void SessionHost::scheduleReviewScratchSweep() {
    // Coalesced and after the change that asked for it: a team commit that ends one review
    // and starts the next, or a turn whose end is still being written, is seen as it ends.
    if (reviewScratchSweepPending_)
        return;
    reviewScratchSweepPending_ = true;
    QTimer::singleShot(0, this, [this] {
        reviewScratchSweepPending_ = false;
        sweepReviewScratch();
    });
}

} // namespace faifocode::daemon
