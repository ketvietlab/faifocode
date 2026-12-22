// Links that stand for another folder, NTFS junctions above all: removing, copying and moving
// a tree must never reach through one.
#include "core/PathLinks.h"
#include "TestSymlink.h"
#include "workspace/FileTransfer.h"
#include "workspace/WorkspaceFileIndex.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

#ifdef Q_OS_WIN
#include <vector>

#include <windows.h>
#include <winioctl.h>
#endif

namespace links = faifocode::path_links;
namespace transfer = faifocode::file_transfer;

namespace {

bool write(const QString& path, const QByteArray& bytes) {
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray read(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

// Present as an entry, whether or not it leads anywhere.
bool present(const QString& path) {
    const QFileInfo entry(path);
    return entry.exists() || entry.isSymLink() || links::isLink(path);
}

#ifdef Q_OS_WIN
// A reparse point with a tag of our own, as a filter such as a cloud provider leaves one.
bool setCustomReparsePoint(const QString& path, DWORD tag) {
    const HANDLE handle = CreateFileW(
        QDir::toNativeSeparators(path).toStdWString().c_str(), GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    std::vector<char> data(REPARSE_GUID_DATA_BUFFER_HEADER_SIZE + 4);
    auto* buffer = reinterpret_cast<REPARSE_GUID_DATA_BUFFER*>(data.data());
    buffer->ReparseTag = tag;
    buffer->ReparseDataLength = 4;
    buffer->ReparseGuid = {
        0x6f2a1c90, 0x1d7e, 0x4c3b, {0x9a, 0x11, 0x42, 0x6b, 0x5e, 0x0d, 0x7c, 1}};
    DWORD written = 0;
    const bool set =
        DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, data.data(),
                        static_cast<DWORD>(data.size()), nullptr, 0, &written, nullptr);
    CloseHandle(handle);
    return set;
}
#endif

// A folder on another volume than `folder`, where a move cannot rename and copies instead.
// Empty when this machine offers none.
QString otherVolumeFolder(const QString& folder) {
#ifdef Q_OS_WIN
    // The administrative share of the same disk: renaming across it is refused as across disks.
    if (folder.size() < 3 || folder.at(1) != u':')
        return {};
    const QString share = QStringLiteral("//localhost/%1$%2").arg(folder.at(0)).arg(folder.mid(2));
    return QFileInfo(share).isDir() ? share : QString();
#else
    const QString shared = QStringLiteral("/dev/shm");
    const QStorageInfo volume(shared);
    return volume.isValid() && volume.device() != QStorageInfo(folder).device() ? shared
                                                                                : QString();
#endif
}

} // namespace

class PathLinksTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        directory_ = std::make_unique<QTemporaryDir>();
        QVERIFY(directory_->isValid());
        root_ = QFileInfo(directory_->path()).canonicalFilePath();
        tree_ = root_ + "/tree";
        outside_ = root_ + "/outside";
        QVERIFY(write(tree_ + "/a/b/inside.txt", "inside"));
        QVERIFY(write(outside_ + "/keep.txt", "keep"));
        QVERIFY(write(outside_ + "/sub/deep.txt", "deep"));
    }

    void cleanup() {
        // Without following links, so a failure here cannot reach past the temporary folder.
        QVERIFY(links::removeRecursively(root_));
        directory_.reset();
    }

    void onlyLinksAreLinks() {
        QVERIFY(link(outside_, tree_ + "/link"));
        QVERIFY(links::isLink(tree_ + "/link"));
        QVERIFY(!links::isLink(tree_));
        QVERIFY(!links::isLink(tree_ + "/a/b/inside.txt"));
        QVERIFY(!links::isLink(tree_ + "/missing"));
        QVERIFY(!links::isLink(tree_ + "/link/keep.txt"));
        QVERIFY(!links::isLink(QString()));
        QVERIFY(link(outside_ + "/sub", tree_ + "/broken"));
        QVERIFY(links::removeRecursively(outside_ + "/sub"));
        QVERIFY(links::isLink(tree_ + "/broken"));
    }

    void resolvedPathFollowsLinks() {
        QVERIFY(link(outside_, tree_ + "/link"));
        QCOMPARE(links::resolvedPath(tree_ + "/link/sub"), links::resolvedPath(outside_ + "/sub"));
        QCOMPARE(links::resolvedPath(tree_ + "/link"), links::resolvedPath(outside_));
        QVERIFY(links::resolvedPath(tree_ + "/missing").isEmpty());
        QVERIFY(link(outside_ + "/sub", tree_ + "/broken"));
        QVERIFY(links::removeRecursively(outside_ + "/sub"));
        QVERIFY(links::resolvedPath(tree_ + "/broken").isEmpty());
    }

    void onlyWhatIsReallyBelowAFolderResolvesInsideIt() {
        QVERIFY(link(outside_, tree_ + "/link"));
        QVERIFY(link(tree_ + "/a", tree_ + "/inner"));
        QVERIFY(write(root_ + "/tree-sibling/file.txt", "sibling"));
        QVERIFY(links::resolvesInside(tree_, tree_));
        QVERIFY(links::resolvesInside(tree_ + "/a/b/inside.txt", tree_));
        QVERIFY(links::resolvesInside(tree_ + "/inner/b", tree_));
        QVERIFY(!links::resolvesInside(tree_ + "/link/keep.txt", tree_));
        QVERIFY(!links::resolvesInside(tree_ + "/link", tree_));
        QVERIFY(!links::resolvesInside(root_ + "/tree-sibling/file.txt", tree_));
        QVERIFY(!links::resolvesInside(tree_ + "/missing", tree_));
    }

    void theFileIndexDoesNotListThroughLinks() {
        QVERIFY(link(outside_, tree_ + "/link"));
        const auto listed = [this] {
            QStringList paths = faifocode::collectWorkspaceFiles(tree_).relativePaths;
            paths.sort();
            return paths;
        };
        QCOMPARE(listed(), QStringList{"a/b/inside.txt"});

        // And in a repository, where Git decides what is listed and walks into a junction.
        QCOMPARE(QProcess::execute("git", {"-C", tree_, "init", "-q"}), 0);
        QCOMPARE(listed(), QStringList{"a/b/inside.txt"});
    }

    void removingATreeUnlinksWithoutFollowing() {
        QVERIFY(link(outside_, tree_ + "/link"));
        QVERIFY(link(outside_, tree_ + "/a/b/deep-link"));
        QVERIFY(link(tree_, tree_ + "/a/loop"));
        QVERIFY(link(outside_ + "/sub", tree_ + "/a/broken"));
        QVERIFY(links::removeRecursively(outside_ + "/sub"));
        QVERIFY(write(outside_ + "/second/kept.txt", "second"));
        QVERIFY(link(outside_ + "/second", tree_ + "/a/second"));

        QVERIFY(links::removeRecursively(tree_));

        QVERIFY(!present(tree_));
        QCOMPARE(read(outside_ + "/keep.txt"), QByteArray("keep"));
        QCOMPARE(read(outside_ + "/second/kept.txt"), QByteArray("second"));
    }

    void removingALinkLeavesItsTarget() {
        QVERIFY(link(outside_, tree_ + "/link"));
        QVERIFY(links::removeRecursively(tree_ + "/link/"));
        QVERIFY(!present(tree_ + "/link"));
        QCOMPARE(read(outside_ + "/keep.txt"), QByteArray("keep"));
        QCOMPARE(read(outside_ + "/sub/deep.txt"), QByteArray("deep"));
    }

    void removesAFolderSymlinkWithoutFollowing() {
        const QString error = faifocode::test::createSymlink(outside_, tree_ + "/symlink", true);
        if (!error.isEmpty())
            QSKIP(qPrintable("This account cannot create symbolic links: " + error));
        QVERIFY(faifocode::test::createSymlink(outside_ + "/keep.txt", tree_ + "/a/file-link")
                    .isEmpty());
        QVERIFY(links::removeRecursively(tree_));
        QVERIFY(!present(tree_));
        QCOMPARE(read(outside_ + "/keep.txt"), QByteArray("keep"));
    }

    void removesReadOnlyFiles() {
        const QString object = tree_ + "/a/object";
        QVERIFY(write(object, "read only"));
        QVERIFY(QFile::setPermissions(object, QFile::ReadOwner | QFile::ReadUser));
        QVERIFY(links::removeRecursively(tree_));
        QVERIFY(!present(tree_));
    }

    void removingNothingSucceedsAndAnEmptyPathDoesNot() {
        QVERIFY(links::removeRecursively(root_ + "/missing"));
        QVERIFY(!links::removeRecursively(QString()));
    }

#ifdef Q_OS_WIN
    void removesLinksBeyondTheShortPathLimit() {
        QString deep = tree_;
        while (deep.size() < 300)
            deep += "/a-folder-with-a-long-name-0123456789";
        QVERIFY(QDir().mkpath(deep));
        // mklink cannot name a path this long; the link is made short and moved in.
        QVERIFY(link(outside_, root_ + "/short-link"));
        QVERIFY(QDir().rename(root_ + "/short-link", deep + "/link"));
        QVERIFY(links::isLink(deep + "/link"));
        QVERIFY(links::removeRecursively(tree_));
        QVERIFY(!present(tree_));
        QCOMPARE(read(outside_ + "/keep.txt"), QByteArray("keep"));
    }

    void otherReparsePointsAndShortcutsAreNotLinks() {
        const QString data = tree_ + "/placeholder.bin";
        QVERIFY(write(data, ""));
        QVERIFY(setCustomReparsePoint(data, 0x00000042));
        QVERIFY(!links::isLink(data));
        const QString surrogate = tree_ + "/surrogate.bin";
        QVERIFY(write(surrogate, ""));
        QVERIFY(setCustomReparsePoint(surrogate, 0x20000042));
        QVERIFY(links::isLink(surrogate));
        const QString shortcut = tree_ + "/shortcut.lnk";
        QVERIFY(QFile::link(outside_ + "/keep.txt", shortcut));
        QVERIFY(!links::isLink(shortcut));
        QVERIFY(links::removeRecursively(tree_));
        QCOMPARE(read(outside_ + "/keep.txt"), QByteArray("keep"));
    }
#endif

    void copyingAFolderCopiesLinksAsLinks() {
        QVERIFY(link(outside_, tree_ + "/a/link"));
        QVERIFY(link(root_, tree_ + "/a/loop"));
        QVERIFY(QDir().mkpath(root_ + "/destination"));

        const auto copied = transfer::copyInto(tree_, root_ + "/destination");

        QVERIFY2(copied.ok, qPrintable(copied.error));
        QVERIFY(links::isLink(copied.path + "/a/link"));
        QVERIFY(links::isLink(copied.path + "/a/loop"));
        QCOMPARE(links::resolvedPath(copied.path + "/a/link"), links::resolvedPath(outside_));
        QCOMPARE(read(copied.path + "/a/b/inside.txt"), QByteArray("inside"));
        QCOMPARE(read(outside_ + "/keep.txt"), QByteArray("keep"));
    }

    void copyingOrMovingALinkKeepsItALink() {
        QVERIFY(link(outside_, tree_ + "/link"));
        QVERIFY(QDir().mkpath(root_ + "/copies"));
        QVERIFY(QDir().mkpath(root_ + "/moved"));

        const auto copied = transfer::copyInto(tree_ + "/link", root_ + "/copies");
        QVERIFY2(copied.ok, qPrintable(copied.error));
        QVERIFY(links::isLink(copied.path));
        const auto moved = transfer::moveInto(tree_ + "/link", root_ + "/moved");
        QVERIFY2(moved.ok, qPrintable(moved.error));
        QVERIFY(links::isLink(moved.path));
        QVERIFY(!present(tree_ + "/link"));
        QCOMPARE(read(outside_ + "/keep.txt"), QByteArray("keep"));
    }

    void movingAFolderThatHoldsLinks_data() {
        QTest::addColumn<bool>("otherVolume");
        QTest::newRow("renamed on one volume") << false;
        QTest::newRow("copied to another volume") << true;
    }

    void movingAFolderThatHoldsLinks() {
        QFETCH(bool, otherVolume);
        QVERIFY(link(outside_, tree_ + "/a/link"));
        QVERIFY(link(root_, tree_ + "/a/loop"));
        std::unique_ptr<QTemporaryDir> elsewhere;
        QString destination = root_ + "/destination";
        if (otherVolume) {
            const QString base = otherVolumeFolder(root_);
            if (base.isEmpty())
                QSKIP("This machine has no second volume to move to.");
            elsewhere = std::make_unique<QTemporaryDir>(base + "/path-links-XXXXXX");
            QVERIFY(elsewhere->isValid());
            destination = elsewhere->path();
        }
        QVERIFY(QDir().mkpath(destination));
        if (otherVolume) {
            // The row means nothing unless a rename to there is refused.
            QVERIFY(QDir().mkpath(root_ + "/probe"));
            if (QDir().rename(root_ + "/probe", destination + "/probe"))
                QSKIP("A folder can be renamed to there, so nothing is copied.");
        }

        const auto moved = transfer::moveInto(tree_, destination);

        const bool gone = !present(tree_);
        const bool linked = links::isLink(moved.path + "/a/link");
        const bool looped = links::isLink(moved.path + "/a/loop");
        const QByteArray inside = read(moved.path + "/a/b/inside.txt");
        const QByteArray through = read(moved.path + "/a/link/keep.txt");
        // Not through QTemporaryDir, which follows a junction.
        if (elsewhere)
            QVERIFY(links::removeRecursively(elsewhere->path()));
        QVERIFY2(moved.ok, qPrintable(moved.error));
        QVERIFY(gone);
        QVERIFY(linked);
        QVERIFY(looped);
        QCOMPARE(inside, QByteArray("inside"));
        QCOMPARE(through, QByteArray("keep"));
        QCOMPARE(read(outside_ + "/keep.txt"), QByteArray("keep"));
        QCOMPARE(read(outside_ + "/sub/deep.txt"), QByteArray("deep"));
    }

#ifdef Q_OS_WIN
    void aFolderIsNotCopiedIntoItselfThroughALink() {
        QVERIFY(link(tree_ + "/a", root_ + "/alias"));
        const auto copied = transfer::copyInto(tree_, root_ + "/alias");
        QVERIFY(!copied.ok);
        const auto moved = transfer::moveInto(tree_, root_ + "/alias");
        QVERIFY(!moved.ok);
        QVERIFY(!present(tree_ + "/a/tree"));
        QCOMPARE(read(tree_ + "/a/b/inside.txt"), QByteArray("inside"));
    }
#endif

    // Move to Trash is Explorer's Delete; the platform must not reach through a link either.
    void trashingAFolderLeavesLinkTargets() {
        QVERIFY(link(outside_, tree_ + "/a/link"));
        QString trashed;
        if (!QFile::moveToTrash(tree_, &trashed))
            QSKIP("This session has no Trash.");
        QVERIFY(!present(tree_));
        QCOMPARE(read(outside_ + "/keep.txt"), QByteArray("keep"));
        QCOMPARE(read(outside_ + "/sub/deep.txt"), QByteArray("deep"));
        if (!trashed.isEmpty())
            links::removeRecursively(trashed);
    }

  private:
    static bool link(const QString& target, const QString& path) {
        const QString error = faifocode::test::createFolderLink(target, path);
        if (!error.isEmpty())
            qWarning("%s", qUtf8Printable(error));
        return error.isEmpty();
    }

    std::unique_ptr<QTemporaryDir> directory_;
    QString root_;
    QString tree_;
    QString outside_;
};

QTEST_GUILESS_MAIN(PathLinksTest)

#include "PathLinksTest.moc"
