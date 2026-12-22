// A repository reached through a directory link is the same repository. The link is an NTFS
// junction on Windows, which needs no administrator rights, and a symbolic link elsewhere.
#include "SidebarRepository.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>

#include <filesystem>

using faifocode::discoverSidebarRepository;
using faifocode::sidebarRepositoryKey;

class SidebarRepositoryJunctionTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        directory_ = std::make_unique<QTemporaryDir>();
        QVERIFY(directory_->isValid());
        // The temporary directory itself may sit behind a link (/var on macOS).
        root_ = QFileInfo(directory_->path()).canonicalFilePath();
        QVERIFY(QDir(root_).mkpath(QStringLiteral("real/repo/.git")));
        QVERIFY(QDir(root_).mkpath(QStringLiteral("real/repo/nested")));
        repository_ = root_ + QStringLiteral("/real/repo");
    }

    void cleanup() {
        // Remove the links first: recursive removal would otherwise walk through a junction.
        for (const auto& link : std::as_const(links_)) {
            std::error_code error;
            std::filesystem::remove(link.toStdU16String(), error);
        }
        links_.clear();
        directory_.reset();
    }

    void linkToARepository() {
        const auto moved = link(QStringLiteral("moved"), repository_);
        QCOMPARE(sidebarRepositoryKey(repository_), repository_);
        QCOMPARE(sidebarRepositoryKey(moved), repository_);
        QCOMPARE(sidebarRepositoryKey(moved + QStringLiteral("/nested")), repository_);
        QCOMPARE(discoverSidebarRepository(moved), std::optional<QString>(repository_));
    }

    void linkAboveARepository() {
        const auto moved = link(QStringLiteral("moved"), root_ + QStringLiteral("/real"));
        QCOMPARE(sidebarRepositoryKey(moved + QStringLiteral("/repo")), repository_);
    }

    void linkIntoASubdirectory() {
        const auto nested = link(QStringLiteral("nested"), repository_ + QStringLiteral("/nested"));
        QCOMPARE(sidebarRepositoryKey(nested), repository_);
    }

    void linkToAnotherLink() {
        const auto first = link(QStringLiteral("first"), repository_);
        const auto second = link(QStringLiteral("second"), first);
        QCOMPARE(sidebarRepositoryKey(second), repository_);
    }

    void plainDirectoryThroughALink() {
        const auto real = root_ + QStringLiteral("/real/plain");
        QVERIFY(QDir().mkpath(real));
        const auto moved = link(QStringLiteral("moved"), real);
        QCOMPARE(sidebarRepositoryKey(moved), real);
    }

    void linkedWorktreeWhoseMetadataPathHasALink() {
        const auto moved = link(QStringLiteral("moved"), repository_);
        const auto metadata = repository_ + QStringLiteral("/.git/worktrees/feature");
        const auto checkout = root_ + QStringLiteral("/feature");
        QVERIFY(QDir().mkpath(metadata));
        QVERIFY(QDir().mkpath(checkout));
        write(metadata + QStringLiteral("/commondir"), "../..\n");
        // Written before the repository moved, so it still names the old path.
        write(checkout + QStringLiteral("/.git"),
              "gitdir: " + (moved + QStringLiteral("/.git/worktrees/feature")).toUtf8() + '\n');
        QCOMPARE(sidebarRepositoryKey(checkout), repository_);
    }

    void removedCheckoutBehindALink() {
        const auto moved = link(QStringLiteral("moved"), root_ + QStringLiteral("/real"));
        const auto gone = moved + QStringLiteral("/gone");
#ifdef Q_OS_WIN
        QCOMPARE(sidebarRepositoryKey(gone), root_ + QStringLiteral("/real/gone"));
#else
        QCOMPARE(sidebarRepositoryKey(gone), gone);
#endif
    }

    // Broken and cyclic links must come back at once, spelled as written.
    void brokenAndCyclicLinks() {
        const auto target = root_ + QStringLiteral("/gone");
        QVERIFY(QDir().mkpath(target));
        const auto broken = link(QStringLiteral("broken"), target);
        QVERIFY(QDir().rmdir(target));

        const auto other = root_ + QStringLiteral("/other");
        QVERIFY(QDir().mkpath(other));
        const auto first = link(QStringLiteral("cycleA"), other);
        QVERIFY(QDir().rmdir(other));
        link(QStringLiteral("other"), first);

        for (const auto& path : {broken, first, first + QStringLiteral("/child")}) {
            QCOMPARE(sidebarRepositoryKey(path), path);
            const auto found = discoverSidebarRepository(path);
            QVERIFY(!found || found->isEmpty());
        }
    }

  private:
    QString link(const QString& name, const QString& target) {
        const auto path = root_ + u'/' + name;
#ifdef Q_OS_WIN
        QProcess process;
        process.start(QStringLiteral("cmd.exe"),
                      {QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"),
                       QDir::toNativeSeparators(path), QDir::toNativeSeparators(target)});
        const bool made = process.waitForFinished(10'000) && process.exitCode() == 0;
#else
        std::error_code error;
        std::filesystem::create_directory_symlink(target.toStdU16String(), path.toStdU16String(),
                                                  error);
        const bool made = !error;
#endif
        if (!made)
            qFatal("Unable to create the link %s", qUtf8Printable(path));
        links_.append(path);
        return path;
    }

    static void write(const QString& path, const QByteArray& contents) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(contents), contents.size());
    }

    std::unique_ptr<QTemporaryDir> directory_;
    QString root_;
    QString repository_;
    QStringList links_;
};

QTEST_GUILESS_MAIN(SidebarRepositoryJunctionTest)

#include "SidebarRepositoryJunctionTest.moc"
