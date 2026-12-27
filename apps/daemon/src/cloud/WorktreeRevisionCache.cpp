#include "cloud/WorktreeRevisionCache.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTimeZone>

#include <algorithm>

namespace faifocode::daemon {

namespace {

// The git directory of a worktree: `.git` itself, or the directory a linked worktree's `.git`
// file names. A workspace may be a folder inside a repository, so this walks up as
// ReadOnlyWorkspaceFiles does.
QString gitDirectory(const QString& worktreePath) {
    if (!QFileInfo(worktreePath).isDir())
        return {};
    for (QDir directory(worktreePath);;) {
        const QString dotGit = directory.filePath(QStringLiteral(".git"));
        const QFileInfo info(dotGit);
        if (info.isDir())
            return dotGit;
        if (info.isFile()) {
            QFile file(dotGit);
            if (!file.open(QIODevice::ReadOnly))
                return {};
            const QByteArray line = file.readLine(4096).trimmed();
            if (!line.startsWith("gitdir:"))
                return {};
            return directory.absoluteFilePath(QString::fromUtf8(line.mid(7).trimmed()));
        }
        if (!directory.cdUp())
            return {};
    }
}

void addStamp(QByteArray* out, const QString& path) {
    const QFileInfo info(path);
    out->append(path.toUtf8());
    out->append('\0');
    if (!info.exists()) {
        out->append("missing");
    } else {
        out->append(QByteArray::number(info.size()));
        out->append(':');
        out->append(QByteArray::number(info.lastModified(QTimeZone::UTC).toMSecsSinceEpoch()));
        out->append(':');
        out->append(
            QByteArray::number(info.metadataChangeTime(QTimeZone::UTC).toMSecsSinceEpoch()));
    }
    out->append('\0');
}

QByteArray readMarker(const QString& path) {
    if (!QFileInfo(path).isFile())
        return {};
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readLine(4096).trimmed() : QByteArray{};
}

void addHead(QByteArray* out, const QDir& git) {
    QByteArray head = readMarker(git.filePath(QStringLiteral("HEAD")));
    out->append(head);
    out->append('\0');
    if (!head.startsWith("ref: refs/"))
        return;

    const QString commonMarker = QString::fromUtf8(readMarker(git.filePath("commondir")));
    const QDir common(commonMarker.isEmpty() ? git.absolutePath()
                                             : git.absoluteFilePath(commonMarker));
    // A ref can itself be symbolic. Bound the walk just as Git does.
    for (int depth = 0; depth < 5 && head.startsWith("ref: refs/"); ++depth) {
        const QString ref = QString::fromUtf8(head.mid(5));
        if (QDir::cleanPath(ref) != ref || ref.contains(u'\\') || ref.contains(u'\0'))
            break;
        head = readMarker(common.filePath(ref));
        out->append(head);
        out->append('\0');
    }
    // Packing or deleting a branch may leave no loose ref to read.
    addStamp(out, common.filePath(QStringLiteral("packed-refs")));
    addStamp(out, common.filePath(QStringLiteral("reftable/tables.list")));
}

// How long after the nth failure in a row git is tried again.
qint64 retryDelay(const int failures) {
    if (failures <= 1)
        return 0;
    return std::min(WorktreeRevisionCache::idleMaximumAgeMs,
                    30'000LL << std::min(failures - 2, 10));
}

} // namespace

WorktreeRevisionCache::Stamps WorktreeRevisionCache::stamps(const QString& worktreePath,
                                                            const QList<StoredSession>& sessions) {
    QList<const StoredSession*> ordered;
    for (const StoredSession& session : sessions)
        ordered.append(&session);
    std::sort(ordered.begin(), ordered.end(),
              [](const StoredSession* a, const StoredSession* b) { return a->id < b->id; });
    Stamps out;
    for (const StoredSession* session : ordered) {
        out.state.append(session->id.toUtf8());
        out.state.append('\0');
        out.state.append(QByteArray::number(session->generation));
        out.state.append(':');
        out.state.append(session->state.toUtf8());
        out.state.append('\0');
        out.events.append(QByteArray::number(session->lastCursor));
        out.events.append('\0');
    }
    out.folder = QFileInfo(worktreePath).isDir();
    const QString git = gitDirectory(worktreePath);
    out.repository = !git.isEmpty();
    if (!out.repository) {
        out.head = out.folder ? "no-git" : "no-worktree";
        return out;
    }
    const QDir metadata(git);
    // A ref can move even when HEAD, its reflog and the index are all unchanged.
    addHead(&out.head, metadata);
    addStamp(&out.head, metadata.filePath(QStringLiteral("logs/HEAD")));
    addStamp(&out.index, metadata.filePath(QStringLiteral("index")));
    return out;
}

QByteArray WorktreeRevisionCache::fingerprint(const QString& worktreePath,
                                              const QList<StoredSession>& sessions) {
    const Stamps current = stamps(worktreePath, sessions);
    return current.state + current.events + current.index + current.head;
}

qint64 WorktreeRevisionCache::ageLimit(const QString& worktreePath,
                                       const QList<StoredSession>& sessions,
                                       const qint64 nowMs) const {
    const auto read = readAtMs_.constFind(worktreePath);
    if (read != readAtMs_.constEnd() && nowMs - *read < readInterestMs)
        return maximumAgeMs;
    const bool archived = !sessions.isEmpty() &&
                          std::all_of(sessions.cbegin(), sessions.cend(), [](const auto& session) {
                              return !session.archivedAt.isEmpty();
                          });
    return archived ? archivedMaximumAgeMs : idleMaximumAgeMs;
}

QString WorktreeRevisionCache::revision(const QString& worktreePath,
                                        const QList<StoredSession>& sessions, const qint64 nowMs,
                                        const Compute& compute) {
    const Stamps current = stamps(worktreePath, sessions);
    const auto found = entries_.constFind(worktreePath);
    const bool known = found != entries_.constEnd();
    Entry next = known ? *found : Entry{};
    if (!current.folder) {
        next = {};
        next.stamps = current;
        next.computedAtMs = nowMs;
        entries_.insert(worktreePath, next);
        return {};
    }

    const bool moved = !known || nowMs < next.computedAtMs || next.stamps.head != current.head ||
                       next.stamps.state != current.state;
    const qint64 age = nowMs - next.computedAtMs;
    const qint64 limit = ageLimit(worktreePath, sessions, nowMs);
    bool events = false;
    bool index = false;
    bool aged = false;
    if (next.failures > 0) {
        aged = age >= std::min(retryDelay(next.failures), limit);
    } else if (known) {
        // Only for a known worktree: its first computation answers no event or index write, so it
        // must not hold back the first real one.
        const auto due = [nowMs](const std::optional<qint64>& last) {
            return !last || nowMs - *last >= busyIntervalMs;
        };
        events = next.stamps.events != current.events && due(next.eventsComputedAtMs);
        index = next.stamps.index != current.index && due(next.indexComputedAtMs);
        // Up to an eighth early, by path, so worktrees first seen together do not stay in step.
        const qint64 interval = std::min(next.intervalMs, limit);
        aged = age >= interval - qint64(qHash(worktreePath, 0) % size_t(interval / 8));
    }
    if (!moved && !events && !index && !aged)
        return next.revision;

    const QString revision = compute(worktreePath);
    // An empty revision from a repository is a failed git run (an error or a timeout): nothing is
    // published until a retry succeeds. Outside a repository empty is the answer.
    const bool failed = revision.isEmpty() && current.repository;
    const bool quiet =
        !moved && !events && !index && !failed && next.failures == 0 && next.revision == revision;
    next.intervalMs = quiet ? std::min(next.intervalMs * 2, archivedMaximumAgeMs) : maximumAgeMs;
    // `moved` covers a clock that went back, where the times kept below would lie ahead.
    if (moved) {
        next.eventsComputedAtMs.reset();
        next.indexComputedAtMs.reset();
    }
    if (events)
        next.eventsComputedAtMs = nowMs;
    if (index)
        next.indexComputedAtMs = nowMs;
    next.failures = failed ? (moved ? 1 : next.failures + 1) : 0;
    next.stamps = current;
    next.revision = revision;
    next.computedAtMs = nowMs;
    entries_.insert(worktreePath, next);
    return revision;
}

void WorktreeRevisionCache::noteReads(const QSet<QString>& worktreePaths, const qint64 nowMs) {
    for (const QString& path : worktreePaths)
        readAtMs_.insert(path, nowMs);
}

void WorktreeRevisionCache::retain(const QList<StoredSession>& stored) {
    QSet<QString> used;
    for (const StoredSession& session : stored)
        used.insert(session.worktreePath);
    entries_.removeIf(
        [&](const QHash<QString, Entry>::iterator entry) { return !used.contains(entry.key()); });
    readAtMs_.removeIf(
        [&](const QHash<QString, qint64>::iterator entry) { return !used.contains(entry.key()); });
}

} // namespace faifocode::daemon
