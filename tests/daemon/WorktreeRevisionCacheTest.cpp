#include "cloud/WorktreeRevisionCache.h"
#include "cloud/WorktreeBranches.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode::daemon;

namespace {
StoredSession session(const QString& id, const QString& worktree, const qint64 cursor) {
    StoredSession stored;
    stored.id = id;
    stored.worktreePath = worktree;
    stored.state = QStringLiteral("ready");
    stored.lastCursor = cursor;
    return stored;
}

void write(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(bytes);
}
} // namespace

class WorktreeRevisionCacheTest final : public QObject {
    Q_OBJECT

  private slots:
    // The heartbeat runs git for a worktree again only when a conversation on it, git's HEAD or
    // index moved, or the cached revision has aged out.
    void revisionIsComputedOnlyWhenItMayHaveChanged() {
        QTemporaryDir dir;
        const QString worktree = dir.path();
        QVERIFY(QDir(worktree).mkpath(QStringLiteral(".git")));
        write(QDir(worktree).filePath(QStringLiteral(".git/HEAD")), "ref: refs/heads/main\n");
        write(QDir(worktree).filePath(QStringLiteral(".git/index")), "index-one");

        WorktreeRevisionCache cache;
        int computed = 0;
        const auto compute = [&computed](const QString&) {
            ++computed;
            return QStringLiteral("revision-%1").arg(computed);
        };
        QList<StoredSession> sessions{session(QStringLiteral("a"), worktree, 1)};
        qint64 now = 1'000'000;
        QCOMPARE(cache.revision(worktree, sessions, now, compute), QString("revision-1"));
        QCOMPARE(cache.revision(worktree, sessions, now + 15'000, compute), QString("revision-1"));
        QCOMPARE(computed, 1);

        // A conversation recorded an event.
        sessions[0].lastCursor = 2;
        QCOMPARE(cache.revision(worktree, sessions, now + 30'000, compute), QString("revision-2"));

        // git wrote its index (a commit, a checkout or `git add`).
        write(QDir(worktree).filePath(QStringLiteral(".git/index")), "index-two-longer");
        QCOMPARE(cache.revision(worktree, sessions, now + 45'000, compute), QString("revision-3"));
        QCOMPARE(cache.revision(worktree, sessions, now + 60'000, compute), QString("revision-3"));

        // Edits made outside any conversation are picked up once the revision ages out.
        now += 45'000 + WorktreeRevisionCache::maximumAgeMs;
        QCOMPARE(cache.revision(worktree, sessions, now, compute), QString("revision-4"));
        // A clock that went back never serves a revision from the future.
        QCOMPARE(cache.revision(worktree, sessions, now - 1, compute), QString("revision-5"));
        QCOMPARE(computed, 5);
    }

    // A commit with nothing staged moves HEAD through the branch ref, which only the reflog shows.
    void headMoveWithoutIndexChangeIsNoticed() {
        QTemporaryDir dir;
        const QString worktree = dir.path();
        QVERIFY(QDir(worktree).mkpath(QStringLiteral(".git/logs")));
        write(QDir(worktree).filePath(QStringLiteral(".git/HEAD")), "ref: refs/heads/main\n");
        write(QDir(worktree).filePath(QStringLiteral(".git/logs/HEAD")), "one\n");
        const QList<StoredSession> sessions{session(QStringLiteral("a"), worktree, 1)};
        const QByteArray before = WorktreeRevisionCache::fingerprint(worktree, sessions);
        write(QDir(worktree).filePath(QStringLiteral(".git/logs/HEAD")), "one\ntwo\n");
        QVERIFY(WorktreeRevisionCache::fingerprint(worktree, sessions) != before);
    }

    // A workspace rooted in a folder of a repository uses that repository's git directory.
    void subfolderWorkspaceUsesTheEnclosingRepository() {
        QTemporaryDir dir;
        const QString folder = QDir(dir.path()).filePath(QStringLiteral("packages/app"));
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(QDir(dir.path()).mkpath(QStringLiteral(".git")));
        write(QDir(dir.path()).filePath(QStringLiteral(".git/index")), "one");
        const QList<StoredSession> sessions{session(QStringLiteral("a"), folder, 1)};
        const QByteArray before = WorktreeRevisionCache::fingerprint(folder, sessions);
        QVERIFY(!before.endsWith("no-git"));
        write(QDir(dir.path()).filePath(QStringLiteral(".git/index")), "two-longer");
        QVERIFY(WorktreeRevisionCache::fingerprint(folder, sessions) != before);
    }

    // A failed git run (an error or a timeout) is tried again on the next heartbeat; outside a
    // repository an empty revision is the answer and is kept.
    void failedComputationIsNotKept() {
        QTemporaryDir dir;
        const QString repository = QDir(dir.path()).filePath(QStringLiteral("repo"));
        const QString plain = QDir(dir.path()).filePath(QStringLiteral("plain"));
        QVERIFY(QDir().mkpath(repository + QStringLiteral("/.git")));
        QVERIFY(QDir().mkpath(plain));
        // QTemporaryDir may itself sit inside a repository; skip the plain half then.
        int computed = 0;
        const auto fail = [&computed](const QString&) {
            ++computed;
            return QString();
        };
        WorktreeRevisionCache cache;
        const QList<StoredSession> inRepository{session(QStringLiteral("a"), repository, 1)};
        QVERIFY(cache.revision(repository, inRepository, 0, fail).isEmpty());
        QVERIFY(cache.revision(repository, inRepository, 15'000, fail).isEmpty());
        QCOMPARE(computed, 2);
        if (WorktreeRevisionCache::fingerprint(plain, {}).endsWith("no-git")) {
            computed = 0;
            cache.revision(plain, {}, 0, fail);
            cache.revision(plain, {}, 15'000, fail);
            QCOMPARE(computed, 1);
        }
    }

    void linkedWorktreeFollowsItsGitFile() {
        QTemporaryDir dir;
        const QString worktree = QDir(dir.path()).filePath(QStringLiteral("wt"));
        const QString gitDir = QDir(dir.path()).filePath(QStringLiteral("repo/.git/worktrees/wt"));
        QVERIFY(QDir().mkpath(worktree));
        QVERIFY(QDir().mkpath(gitDir));
        write(QDir(worktree).filePath(QStringLiteral(".git")), "gitdir: " + gitDir.toUtf8() + "\n");
        write(QDir(gitDir).filePath(QStringLiteral("HEAD")), "0123456789\n");
        const QList<StoredSession> sessions{session(QStringLiteral("a"), worktree, 1)};
        const QByteArray before = WorktreeRevisionCache::fingerprint(worktree, sessions);
        write(QDir(gitDir).filePath(QStringLiteral("HEAD")), "0123456789abcdef\n");
        QVERIFY(WorktreeRevisionCache::fingerprint(worktree, sessions) != before);
    }

    void linkedWorktreeInvalidatesWhenSharedBranchMovesOrDisappears() {
        QTemporaryDir dir;
        const QString worktree = dir.filePath(QStringLiteral("checkout"));
        const QString git = dir.filePath(QStringLiteral("repo/.git/worktrees/checkout"));
        const QString branch = dir.filePath(QStringLiteral("repo/.git/refs/heads/topic"));
        QVERIFY(QDir().mkpath(worktree));
        QVERIFY(QDir().mkpath(git));
        QVERIFY(QDir().mkpath(QFileInfo(branch).absolutePath()));
        write(QDir(worktree).filePath(QStringLiteral(".git")), "gitdir: " + git.toUtf8() + "\n");
        write(QDir(git).filePath(QStringLiteral("commondir")), "../..\n");
        write(QDir(git).filePath(QStringLiteral("HEAD")), "ref: refs/heads/topic\n");
        write(branch, QByteArray(40, 'a') + '\n');

        WorktreeRevisionCache cache;
        const auto compute = [&branch](const QString&) {
            QFile file(branch);
            return file.open(QIODevice::ReadOnly) ? QString::fromLatin1(file.readAll().trimmed())
                                                  : QString();
        };
        QCOMPARE(cache.revision(worktree, {}, 0, compute), QString(40, u'a'));
        write(branch, QByteArray(40, 'b') + '\n');
        QCOMPARE(cache.revision(worktree, {}, 1, compute), QString(40, u'b'));
        QVERIFY(QFile::remove(branch));
        QVERIFY(cache.revision(worktree, {}, 2, compute).isEmpty());
    }

    void reftableAppendInvalidatesCachedRevision() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto git = [&dir](const QStringList& arguments, QByteArray* output = nullptr) {
            QProcess process;
            auto environment = QProcessEnvironment::systemEnvironment();
            environment.insert("GIT_TEST_REFTABLE_AUTOCOMPACTION", "false");
            process.setProcessEnvironment(environment);
            process.setWorkingDirectory(dir.path());
            process.start(QStringLiteral("git"), arguments);
            const bool ok = process.waitForFinished() &&
                            process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
            if (output)
                *output = (ok ? process.readAllStandardOutput() : process.readAllStandardError())
                              .trimmed();
            return ok;
        };
        QByteArray error;
        if (!git({"init", "-q", "-b", "main", "--ref-format=reftable"}, &error)) {
            QVERIFY2(error.contains("ref-format") || error.contains("reftable"), error.constData());
            QSKIP("Git does not support reftable repositories.");
        }
        QVERIFY(git({"config", "user.name", "Fixture"}));
        QVERIFY(git({"config", "user.email", "fixture@example.invalid"}));
        QVERIFY(git({"-c", "commit.gpgsign=false", "commit", "--allow-empty", "-qm", "First"}));
        QByteArray tree;
        QVERIFY(git({"rev-parse", "HEAD^{tree}"}, &tree));
        QByteArray next;
        QVERIFY(git({"commit-tree", QString::fromLatin1(tree), "-m", "Second"}, &next));

        QFile tables(dir.filePath(QStringLiteral(".git/reftable/tables.list")));
        QVERIFY(tables.open(QIODevice::ReadOnly));
        const QByteArray firstTable = tables.readLine();
        const qint64 beforeSize = tables.size();
        tables.close();
        const QByteArray before = WorktreeRevisionCache::fingerprint(dir.path(), {});

        QVERIFY(git({"update-ref", "refs/heads/main", QString::fromLatin1(next)}));
        QVERIFY(tables.open(QIODevice::ReadOnly));
        QCOMPARE(tables.readLine(), firstTable);
        QVERIFY(tables.size() > beforeSize);
        QVERIFY(WorktreeRevisionCache::fingerprint(dir.path(), {}) != before);
    }

    void branchListingReflectsExternalDeletion() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto git = [&dir](const QStringList& arguments) {
            QProcess process;
            process.setWorkingDirectory(dir.path());
            process.start(QStringLiteral("git"), arguments);
            QVERIFY(process.waitForFinished());
            QCOMPARE(process.exitCode(), 0);
        };
        git({"init", "-q", "-b", "main"});
        git({"-c", "user.name=Fixture", "-c", "user.email=fixture@example.invalid", "-c",
             "commit.gpgsign=false", "commit", "--allow-empty", "-qm", "Initial commit"});
        git({"branch", "review-topic"});
        const auto before = readRepositoryBranches(dir.path());
        QVERIFY(before.ok);
        QVERIFY(before.local.contains(QStringLiteral("review-topic")));
        git({"branch", "-d", "review-topic"});
        const auto after = readRepositoryBranches(dir.path());
        QVERIFY(after.ok);
        QVERIFY(!after.local.contains(QStringLiteral("review-topic")));
    }

    // An hour of heartbeats over the mix a long-lived journal holds, against the rule this
    // replaced: compute when anything in the fingerprint moved or after two minutes.
    void idleArchivedAndMissingWorktreesAreRarelyComputed() {
        QTemporaryDir dir;
        struct Tracked {
            QString path;
            QList<StoredSession> sessions;
            QByteArray formerFingerprint;
            qint64 formerAt{0};
        };
        QList<Tracked> worktrees;
        const auto add = [&](const QString& name, const bool present, const bool archived) {
            const QString path = dir.filePath(name);
            if (present) {
                QVERIFY(QDir().mkpath(path + QStringLiteral("/.git")));
                write(path + QStringLiteral("/.git/HEAD"), "ref: refs/heads/main\n");
            }
            StoredSession stored = session(name, path, 1);
            if (archived)
                stored.archivedAt = QStringLiteral("2026-12-01T00:00:00.000Z");
            worktrees.append({path, {stored}, {}, 0});
        };
        for (int index = 0; index < 20; ++index) {
            add(QStringLiteral("idle-%1").arg(index), true, false);
            add(QStringLiteral("archived-%1").arg(index), true, true);
            add(QStringLiteral("missing-%1").arg(index), false, true);
        }

        WorktreeRevisionCache cache;
        QHash<QString, int> computed;
        QHash<QString, int> former;
        const auto compute = [&computed](const QString& path) {
            ++computed[QFileInfo(path).fileName().section(u'-', 0, 0)];
            return QStringLiteral("same");
        };
        constexpr qint64 formerMaximumAgeMs = 2 * 60 * 1'000;
        for (qint64 now = 0; now < 60 * 60 * 1'000; now += 15'000) {
            for (Tracked& tracked : worktrees) {
                cache.revision(tracked.path, tracked.sessions, now, compute);
                const QByteArray current =
                    WorktreeRevisionCache::fingerprint(tracked.path, tracked.sessions);
                if (tracked.formerFingerprint != current ||
                    now - tracked.formerAt >= formerMaximumAgeMs) {
                    ++former[QFileInfo(tracked.path).fileName().section(u'-', 0, 0)];
                    tracked.formerFingerprint = current;
                    tracked.formerAt = now;
                }
            }
        }
        for (const char* kind : {"idle", "archived", "missing"})
            qInfo("%s: %d computations, %d before", kind, computed.value(kind), former.value(kind));
        QCOMPARE(computed.value("missing"), 0);
        QVERIFY(computed.value("idle") > 0);
        QVERIFY(computed.value("archived") > 0);
        // Counted without the missing ones, whose computation never reached git.
        const int now = computed.value("idle") + computed.value("archived");
        const int before = former.value("idle") + former.value("archived");
        QVERIFY2(now * 10 <= before * 3,
                 qPrintable(QStringLiteral("%1 of %2").arg(now).arg(before)));
    }

    void streamingConversationIsComputedOncePerBusyInterval() {
        QTemporaryDir dir;
        const QString worktree = dir.path();
        QVERIFY(QDir(worktree).mkpath(QStringLiteral(".git")));
        write(dir.filePath(QStringLiteral(".git/HEAD")), "ref: refs/heads/main\n");
        write(dir.filePath(QStringLiteral(".git/index")), "index");
        WorktreeRevisionCache cache;
        int computed = 0;
        const auto compute = [&computed](const QString&) {
            return QStringLiteral("revision-%1").arg(++computed);
        };
        QList<StoredSession> sessions{session(QStringLiteral("a"), worktree, 1)};
        sessions[0].state = QStringLiteral("running");
        cache.revision(worktree, sessions, 0, compute);
        qint64 now = 0;
        // Ten minutes in which every heartbeat finds a new event: the first is noticed at
        // once, then one computation a minute.
        for (int beat = 1; beat <= 40; ++beat) {
            now += 15'000;
            ++sessions[0].lastCursor;
            cache.revision(worktree, sessions, now, compute);
        }
        QCOMPARE(computed, 11);
        // The events since the last computation are not forgotten when the stream pauses.
        now += WorktreeRevisionCache::busyIntervalMs;
        cache.revision(worktree, sessions, now, compute);
        QCOMPARE(computed, 12);
        // The turn ends inside the interval: its result is published at once.
        ++sessions[0].lastCursor;
        cache.revision(worktree, sessions, now + 15'000, compute);
        QCOMPARE(computed, 12);
        sessions[0].state = QStringLiteral("ready");
        cache.revision(worktree, sessions, now + 30'000, compute);
        QCOMPARE(computed, 13);
    }

    // The limits written in WorktreeRevisionCache.h, with a heartbeat every 15 seconds.
    void changesAreNoticedWithinTheirLimits() {
        QTemporaryDir dir;
        const QString worktree = dir.path();
        QVERIFY(QDir(worktree).mkpath(QStringLiteral(".git/refs/heads")));
        write(dir.filePath(QStringLiteral(".git/HEAD")), "ref: refs/heads/main\n");
        write(dir.filePath(QStringLiteral(".git/refs/heads/main")), "one\n");
        write(dir.filePath(QStringLiteral(".git/index")), "index");
        WorktreeRevisionCache cache;
        QString content = QStringLiteral("content-0");
        const auto compute = [&content](const QString&) { return content; };
        QList<StoredSession> sessions{session(QStringLiteral("a"), worktree, 1)};
        qint64 now = 0;
        int version = 0;
        const auto beat = [&] {
            now += 15'000;
            return cache.revision(worktree, sessions, now, compute);
        };
        // How long after an edit no conversation made a heartbeat publishes it.
        const auto noticedAfter = [&] {
            content = QStringLiteral("content-%1").arg(++version);
            const qint64 edited = now;
            while (beat() != content && now - edited < 3 * 60 * 60 * 1'000) {
            }
            return now - edited;
        };
        const auto idleFor = [&](const qint64 duration) {
            for (const qint64 end = now + duration; now < end;)
                beat();
        };
        cache.revision(worktree, sessions, now, compute);

        idleFor(60 * 60 * 1'000);
        content = QStringLiteral("content-%1").arg(++version);
        write(dir.filePath(QStringLiteral(".git/HEAD")), "ref: refs/heads/other\n");
        QCOMPARE(beat(), content);

        idleFor(60 * 60 * 1'000);
        content = QStringLiteral("content-%1").arg(++version);
        write(dir.filePath(QStringLiteral(".git/index")), "index-one");
        QCOMPARE(beat(), content);
        // Written again at once: published when the busy interval is over.
        content = QStringLiteral("content-%1").arg(++version);
        write(dir.filePath(QStringLiteral(".git/index")), "index-one-two");
        QVERIFY(beat() != content);
        idleFor(WorktreeRevisionCache::busyIntervalMs - 15'000);
        QCOMPARE(cache.revision(worktree, sessions, now, compute), content);

        constexpr qint64 heartbeat = 15'000;
        idleFor(60 * 60 * 1'000);
        qint64 delay = noticedAfter();
        QVERIFY2(delay <= WorktreeRevisionCache::idleMaximumAgeMs + heartbeat,
                 qPrintable(QString::number(delay)));
        // A worktree that did change is looked at more often again.
        delay = noticedAfter();
        QVERIFY2(delay <= WorktreeRevisionCache::maximumAgeMs + heartbeat,
                 qPrintable(QString::number(delay)));

        // A device reading the files brings back the short limit, at once for an old revision.
        idleFor(60 * 60 * 1'000);
        while (cache.revision(worktree, sessions, now, compute) != content)
            beat();
        idleFor(WorktreeRevisionCache::maximumAgeMs);
        cache.noteReads({worktree}, now);
        idleFor(WorktreeRevisionCache::maximumAgeMs);
        delay = noticedAfter();
        QVERIFY2(delay <= WorktreeRevisionCache::maximumAgeMs + heartbeat,
                 qPrintable(QString::number(delay)));

        sessions[0].archivedAt = QStringLiteral("2026-12-01T00:00:00.000Z");
        idleFor(3 * 60 * 60 * 1'000);
        delay = noticedAfter();
        QVERIFY2(delay <= WorktreeRevisionCache::archivedMaximumAgeMs + heartbeat,
                 qPrintable(QString::number(delay)));
        // Restored from the archive: the ordinary limit applies to the revision already held.
        idleFor(3 * 60 * 60 * 1'000);
        sessions[0].archivedAt.clear();
        delay = noticedAfter();
        QVERIFY2(delay <= WorktreeRevisionCache::idleMaximumAgeMs + heartbeat,
                 qPrintable(QString::number(delay)));
    }

    void readOfAnOldRevisionIsFollowedByAComputation() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath(QStringLiteral(".git")));
        WorktreeRevisionCache cache;
        int computed = 0;
        const auto compute = [&computed](const QString&) {
            ++computed;
            return QStringLiteral("same");
        };
        const QList<StoredSession> sessions{session(QStringLiteral("a"), dir.path(), 1)};
        qint64 now = 0;
        cache.revision(dir.path(), sessions, now, compute);
        now += WorktreeRevisionCache::maximumAgeMs;
        cache.revision(dir.path(), sessions, now, compute);
        QCOMPARE(computed, 2);
        now += WorktreeRevisionCache::maximumAgeMs;
        cache.revision(dir.path(), sessions, now, compute);
        QCOMPARE(computed, 2);
        cache.noteReads({dir.path()}, now);
        cache.revision(dir.path(), sessions, now, compute);
        QCOMPARE(computed, 3);
    }

    void failingGitIsRetriedLessAndLessOften() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath(QStringLiteral(".git")));
        write(dir.filePath(QStringLiteral(".git/HEAD")), "ref: refs/heads/main\n");
        WorktreeRevisionCache cache;
        int computed = 0;
        QString answer;
        const auto compute = [&](const QString&) {
            ++computed;
            return answer;
        };
        const QList<StoredSession> sessions{session(QStringLiteral("a"), dir.path(), 1)};
        qint64 now = 0;
        for (; now < 60 * 60 * 1'000; now += 15'000)
            QVERIFY(cache.revision(dir.path(), sessions, now, compute).isEmpty());
        QVERIFY2(computed <= 12, qPrintable(QString::number(computed)));
        // git works again: published within the longest delay, or at once when HEAD moves.
        answer = QStringLiteral("works");
        const qint64 fixed = now;
        while (cache.revision(dir.path(), sessions, now, compute).isEmpty()) {
            now += 15'000;
            QVERIFY(now - fixed <= WorktreeRevisionCache::idleMaximumAgeMs);
        }
        answer.clear();
        write(dir.filePath(QStringLiteral(".git/HEAD")), "ref: refs/heads/other\n");
        QVERIFY(cache.revision(dir.path(), sessions, now, compute).isEmpty());
        for (int beat = 0; beat < 20; ++beat)
            cache.revision(dir.path(), sessions, now += 15'000, compute);
        answer = QStringLiteral("again");
        write(dir.filePath(QStringLiteral(".git/HEAD")), "ref: refs/heads/third\n");
        QCOMPARE(cache.revision(dir.path(), sessions, now + 15'000, compute), answer);
    }

    void removedWorktreeIsNotComputedAndIsNoticedWhenItReturns() {
        QTemporaryDir dir;
        const QString worktree = dir.filePath(QStringLiteral("wt"));
        QVERIFY(QDir().mkpath(worktree + QStringLiteral("/.git")));
        WorktreeRevisionCache cache;
        int computed = 0;
        const auto compute = [&computed](const QString&) {
            return QStringLiteral("revision-%1").arg(++computed);
        };
        QCOMPARE(cache.revision(worktree, {}, 0, compute), QString("revision-1"));
        QVERIFY(QDir(worktree).removeRecursively());
        QVERIFY(cache.revision(worktree, {}, 15'000, compute).isEmpty());
        QVERIFY(cache.revision(worktree, {}, 90 * 60 * 1'000, compute).isEmpty());
        QCOMPARE(computed, 1);
        QVERIFY(QDir().mkpath(worktree + QStringLiteral("/.git")));
        QCOMPARE(cache.revision(worktree, {}, 90 * 60 * 1'000 + 15'000, compute),
                 QString("revision-2"));
    }

    void sessionOrderDoesNotMatterAndUnusedWorktreesAreForgotten() {
        QTemporaryDir dir;
        const QString worktree = dir.path();
        const StoredSession a = session(QStringLiteral("a"), worktree, 3);
        const StoredSession b = session(QStringLiteral("b"), worktree, 7);
        QCOMPARE(WorktreeRevisionCache::fingerprint(worktree, {a, b}),
                 WorktreeRevisionCache::fingerprint(worktree, {b, a}));

        WorktreeRevisionCache cache;
        const auto compute = [](const QString&) { return QStringLiteral("r"); };
        cache.revision(worktree, {a}, 0, compute);
        cache.revision(QStringLiteral("/missing/worktree"), {}, 0, compute);
        QCOMPARE(cache.size(), 2);
        cache.retain({a});
        QCOMPARE(cache.size(), 1);
        cache.retain({});
        QCOMPARE(cache.size(), 0);
    }
};

QTEST_GUILESS_MAIN(WorktreeRevisionCacheTest)
#include "WorktreeRevisionCacheTest.moc"
