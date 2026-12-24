#include "cloud/PathIdCache.h"
#include "cloud/CloudControlSupport.h"
#include "cloud/OpenSslProvider.h"

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QtTest>

#include <atomic>
#include <thread>
#include <vector>

using namespace faifocode::daemon;

namespace {
const QByteArray salt(32, 's');
const QByteArray otherSalt(32, 'o');

QString expected(const QByteArray& kind, const QString& path, const QByteArray& key) {
    return QString::fromLatin1(QMessageAuthenticationCode::hash(kind + '\n' + path.toUtf8(), key,
                                                                QCryptographicHash::Sha256)
                                   .toHex());
}

QString numbered(const qsizetype index) { return QStringLiteral("/work/tree-%1").arg(index); }
} // namespace

class PathIdCacheTest final : public QObject {
    Q_OBJECT
  private slots:
    // As the engine does; a full cache takes minutes to hash without it on some Qt builds.
    void initTestCase() { QVERIFY(faifocode::control_crypto::keepDefaultProviderLoaded()); }

    // The relay and paired phones already hold ids made this way, so the value must not change.
    void idIsTheKeyedHashOfKindAndPath() {
        PathIdCache cache;
        const QString path = QStringLiteral("/work/d\u1EF1 \u00E1n");
        for (int round = 0; round < 2; ++round) {
            QCOMPARE(cache.id("worktree", path, salt), expected("worktree", path, salt));
            QCOMPARE(cache.id("repository", path, salt), expected("repository", path, salt));
        }
        QVERIFY(cache.id("worktree", path, salt) != cache.id("repository", path, salt));
        QCOMPARE(cloud_control::opaquePathId("worktree", path, salt),
                 expected("worktree", path, salt));
    }

    void aKnownPathIsNotHashedAgain() {
        PathIdCache cache;
        for (int heartbeat = 0; heartbeat < 5; ++heartbeat)
            for (int i = 0; i < 100; ++i)
                QCOMPARE(cache.id("worktree", numbered(i), salt).size(), 64);
        QCOMPARE(cache.computed(), 100);
        QCOMPARE(cache.size(), 100);
    }

    void anotherSaltForgetsTheIdsOfThePreviousOne() {
        PathIdCache cache;
        const QString path = numbered(1);
        const QString first = cache.id("worktree", path, salt);
        const QString second = cache.id("worktree", path, otherSalt);
        QCOMPARE(second, expected("worktree", path, otherSalt));
        QVERIFY(first != second);
        QCOMPARE(cache.size(), 1);
        QCOMPARE(cache.id("worktree", path, salt), first);
    }

    void anEmptySaltHasNoId() {
        PathIdCache cache;
        QVERIFY(cache.id("worktree", numbered(1), {}).isEmpty());
        QCOMPARE(cache.size(), 0);
    }

    void aFullCacheStartsOver() {
        PathIdCache cache;
        for (qsizetype i = 0; i <= PathIdCache::maximumEntries; ++i)
            (void)cache.id("worktree", numbered(i), salt);
        QCOMPARE(cache.size(), 1);
        QCOMPARE(cache.id("worktree", numbered(0), salt), expected("worktree", numbered(0), salt));
    }

    // The heartbeat thread and the main thread ask at the same time, here with different salts.
    void threadsGetTheirOwnIds() {
        PathIdCache cache;
        std::atomic<int> wrong{0};
        std::vector<std::thread> threads;
        for (int worker = 0; worker < 4; ++worker)
            threads.emplace_back([&cache, &wrong, key = worker % 2 ? salt : otherSalt] {
                for (int i = 0; i < 2'000; ++i) {
                    const QString path = numbered(i % 50);
                    if (cache.id("worktree", path, key) != expected("worktree", path, key))
                        ++wrong;
                }
            });
        for (auto& thread : threads)
            thread.join();
        QCOMPARE(wrong.load(), 0);
    }
};

QTEST_GUILESS_MAIN(PathIdCacheTest)
#include "PathIdCacheTest.moc"
