#pragma once

#include "storage/LocalJournal.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QSet>
#include <QString>

#include <functional>
#include <optional>

namespace faifocode::daemon {

// The workspace revision each heartbeat publishes for a worktree (a hash of HEAD, the status and
// dirty content). Computing it runs git several times per worktree, which for every stored
// conversation every heartbeat kept a daemon thread busy without end.
//
// What makes a revision due, and so how late a change can be published (plus one heartbeat):
//   - HEAD, its ref or reflog moved, or a conversation on the worktree changed state: at once.
//   - A conversation recorded an event, or git wrote the index: at once, then at most once per
//     busyIntervalMs for each of the two, so a streaming turn does not run git every heartbeat.
//     The end of a turn is a change of state.
//   - Nothing moved (only an edit made outside any conversation could change it): after
//     maximumAgeMs, doubled each time the revision comes out the same, up to idleMaximumAgeMs,
//     or archivedMaximumAgeMs when every conversation on the worktree is archived.
//   - A device read the worktree's files: maximumAgeMs again for the next readInterestMs.
//   - git failed: the next heartbeat, then after a delay that doubles up to idleMaximumAgeMs.
//
// Publishing an older revision is safe: a revision only names what a device asks for. Reads are
// served from the worktree as it is now, the relay accepts the revision it lists, and every
// heartbeat publishes the cached one again. A device only learns later that something changed.
class WorktreeRevisionCache final {
  public:
    using Compute = std::function<QString(const QString& worktreePath)>;

    static constexpr qint64 maximumAgeMs = 2 * 60 * 1'000;
    static constexpr qint64 idleMaximumAgeMs = 10 * 60 * 1'000;
    static constexpr qint64 archivedMaximumAgeMs = 60 * 60 * 1'000;
    static constexpr qint64 busyIntervalMs = 60 * 1'000;
    static constexpr qint64 readInterestMs = 10 * 60 * 1'000;

    // The revision of the worktree the given conversations use, computed with `compute` only
    // when the cached one is due. Empty, without computing, when the worktree is gone.
    QString revision(const QString& worktreePath, const QList<StoredSession>& sessions,
                     qint64 nowMs, const Compute& compute);

    // A device read these worktrees' files.
    void noteReads(const QSet<QString>& worktreePaths, qint64 nowMs);

    // Forgets worktrees no stored conversation uses any more.
    void retain(const QList<StoredSession>& stored);

    [[nodiscard]] qsizetype size() const { return entries_.size(); }

    // What a cached revision depends on besides time; exposed for tests.
    static QByteArray fingerprint(const QString& worktreePath,
                                  const QList<StoredSession>& sessions);

  private:
    struct Stamps {
        QByteArray state;  // each conversation's generation and state
        QByteArray events; // each conversation's last event
        QByteArray index;
        QByteArray head; // HEAD, its ref and reflog; or that there is no repository or folder
        bool repository{false};
        bool folder{false};
    };
    struct Entry {
        Stamps stamps;
        QString revision;
        qint64 computedAtMs{0};
        // When an event, or a written index, last made the revision due.
        std::optional<qint64> eventsComputedAtMs;
        std::optional<qint64> indexComputedAtMs;
        qint64 intervalMs{maximumAgeMs};
        int failures{0};
    };

    static Stamps stamps(const QString& worktreePath, const QList<StoredSession>& sessions);
    [[nodiscard]] qint64 ageLimit(const QString& worktreePath, const QList<StoredSession>& sessions,
                                  qint64 nowMs) const;

    QHash<QString, Entry> entries_;
    QHash<QString, qint64> readAtMs_;
};

} // namespace faifocode::daemon
