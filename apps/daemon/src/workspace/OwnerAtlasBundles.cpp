#include "workspace/OwnerAtlasBundles.h"

#include "workspace/AtlasIndex.h"
#include "workspace/OwnerWorkspaceFiles.h"
#include "workspace/ReadOnlyWorkspaceFileAccess.h"

#include "core/PathLinks.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QStringDecoder>

#include <algorithm>
#include <utility>
#include <vector>

#if defined(Q_OS_UNIX)
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <QDirIterator>
#endif

namespace faifocode::daemon {
namespace {

using workspace_file_access::OpenResult;

QJsonObject failed(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QJsonObject notFound() { return failed("not_found", "This Atlas no longer exists."); }

QJsonObject unreadable(const QString& name) {
    return failed("unreadable", QStringLiteral("%1 could not be read.").arg(name));
}

QJsonObject conflict() {
    return failed("conflict", "The Atlas changed on the machine while it was read.");
}

QString mebibytes(const qint64 bytes) {
    return QString::number(double(bytes) / (1024 * 1024), 'g', 4) + QStringLiteral(" MiB");
}

struct Entry final {
    QString name; // Relative to the bundle, with '/' between folders.
    qint64 size{0};
};

struct Walk final {
    const OwnerAtlasBundles::Limits& limits;
    std::vector<Entry> files;
    // Folders with nothing listed in them. A window watches them too: the first file may come.
    QStringList emptyFolders;
    qint64 bytes{0};
    qsizetype nameBytes{0};
    int visited{0};
    int links{0};
    int hidden{0};
    int other{0};
    QJsonObject failure{};

    bool stop(const QJsonObject& reason) {
        failure = reason;
        return false;
    }
    bool visit() {
        return ++visited <= limits.entries ||
               stop(failed("too_large",
                           QStringLiteral("This Atlas has more than %1 files and folders, the most "
                                          "that open from a Linux machine.")
                               .arg(limits.entries)));
    }
    bool descend(const int depth) {
        return depth < limits.depth ||
               stop(failed("too_large", QStringLiteral("This Atlas has more than %1 folders inside "
                                                       "each other.")
                                            .arg(limits.depth)));
    }
    bool fits(const QString& name, const qint64 size, const qint64 total) {
        if (size > limits.fileBytes)
            return stop(failed("too_large", QStringLiteral("%1 is larger than %2, the most that "
                                                           "opens from a Linux machine.")
                                                .arg(name, mebibytes(limits.fileBytes))));
        if (total > limits.bundleBytes)
            return stop(failed("too_large", QStringLiteral("This Atlas is larger than %1, the most "
                                                           "that opens from a Linux machine.")
                                                .arg(mebibytes(limits.bundleBytes))));
        return true;
    }
    bool fitsReply(const QString& name) {
        nameBytes += QJsonDocument(QJsonArray{name}).toJson(QJsonDocument::Compact).size();
        return nameBytes <= limits.nameBytes ||
               stop(failed("too_large", "The file names of this Atlas are too long to list."));
    }
    [[nodiscard]] size_t listed() const { return files.size() + size_t(emptyFolders.size()); }
    // After the folder `prefix` was read; `before` is listed() from when that began.
    bool leave(const QString& prefix, const size_t before) {
        if (prefix.isEmpty() || listed() != before)
            return true;
        emptyFolders.append(prefix.chopped(1));
        return fitsReply(emptyFolders.constLast());
    }
    bool add(const QString& name, const qint64 size) {
        if (qsizetype(files.size()) == limits.files)
            return stop(failed("too_large", QStringLiteral("This Atlas has more than %1 files, the "
                                                           "most that open from a Linux machine.")
                                                .arg(limits.files)));
        if (!fitsReply(name))
            return false;
        bytes += size;
        files.push_back({name, size});
        return fits(name, size, bytes);
    }
};

#if defined(Q_OS_UNIX)

// The bundle's folder, held open: whatever takes its place later is not what is read.
class Bundle final {
  public:
    Bundle(const QString& root, const QString& path) {
        descriptor_ = ::open(QFile::encodeName(root).constData(),
                             O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        for (const auto& segment : path.mid(root.size()).split(u'/', Qt::SkipEmptyParts)) {
            if (descriptor_ < 0)
                break;
            const int next = ::openat(descriptor_, QFile::encodeName(segment).constData(),
                                      O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            const int error = errno;
            ::close(descriptor_);
            descriptor_ = next;
            errno = error;
        }
        denied_ = descriptor_ < 0 && errno != ENOENT && errno != ENOTDIR && errno != ELOOP;
    }
    ~Bundle() {
        if (descriptor_ >= 0)
            ::close(descriptor_);
    }
    Q_DISABLE_COPY_MOVE(Bundle)

    [[nodiscard]] bool isOpen() const { return descriptor_ >= 0; }
    [[nodiscard]] bool denied() const { return denied_; }
    [[nodiscard]] OpenResult open(const QString& name, QFile* file, qint64* size) const {
        const int folder = ::fcntl(descriptor_, F_DUPFD_CLOEXEC, 0);
        return folder < 0 ? OpenResult::Failed
                          : workspace_file_access::openBeneathDirectory(folder, name.split(u'/'),
                                                                        file, size);
    }
    bool walk(Walk& walk) const {
        // Its own open file description: the position of a shared one would move with it.
        const int folder = ::openat(descriptor_, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        return folder < 0 ? walk.stop(unreadable(QStringLiteral("The folder")))
                          : enter(walk, folder, {}, 0);
    }

  private:
    // Closes `folder`.
    static bool enter(Walk& walk, const int folder, const QString& prefix, const int depth) {
        DIR* stream = ::fdopendir(folder);
        if (stream == nullptr) {
            ::close(folder);
            return walk.stop(unreadable(prefix.chopped(1)));
        }
        const auto closing = qScopeGuard([stream] { ::closedir(stream); });
        const size_t before = walk.listed();
        while (const dirent* found = ::readdir(stream)) {
            const QByteArrayView raw(found->d_name);
            if (raw == "." || raw == "..")
                continue;
            if (!walk.visit())
                return false;
            if (raw.startsWith('.')) {
                ++walk.hidden;
                continue;
            }
            QStringDecoder decoder(QStringDecoder::Utf8);
            const QString name = prefix + QString(decoder(raw));
            struct ::stat status{};
            if (decoder.hasError()) {
                ++walk.other;
                continue;
            }
            if (::fstatat(folder, found->d_name, &status, AT_SYMLINK_NOFOLLOW) != 0)
                continue; // Gone since the folder was read.
            if (S_ISREG(status.st_mode)) {
                if (!walk.add(name, qint64(status.st_size)))
                    return false;
            } else if (S_ISDIR(status.st_mode)) {
                if (!walk.descend(depth + 1))
                    return false;
                const int next = ::openat(folder, found->d_name,
                                          O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
                if (next < 0)
                    return walk.stop(errno == ENOENT || errno == ELOOP || errno == ENOTDIR
                                         ? conflict()
                                         : unreadable(name));
                if (!enter(walk, next, name + u'/', depth + 1))
                    return false;
            } else {
                ++(S_ISLNK(status.st_mode) ? walk.links : walk.other);
            }
        }
        return walk.leave(prefix, before);
    }

    int descriptor_{-1};
    bool denied_{false};
};

#else

class Bundle final {
  public:
    Bundle(const QString& root, const QString& path) : path_(path) {
        QString current = root;
        open_ = QFileInfo(path).isDir() && !path_links::isLink(root);
        for (const auto& segment : path.mid(root.size()).split(u'/', Qt::SkipEmptyParts)) {
            current = QDir(current).filePath(segment);
            open_ = open_ && !path_links::isLink(current);
        }
    }

    [[nodiscard]] bool isOpen() const { return open_; }
    [[nodiscard]] bool denied() const { return false; }
    [[nodiscard]] OpenResult open(const QString& name, QFile* file, qint64* size) const {
        return workspace_file_access::openBeneath(path_, name, file, size);
    }
    bool walk(Walk& walk) const { return enter(walk, path_, {}, 0); }

  private:
    static bool enter(Walk& walk, const QString& folder, const QString& prefix, const int depth) {
        QDirIterator entries(folder,
                             QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        const size_t before = walk.listed();
        while (entries.hasNext()) {
            const QFileInfo entry = entries.nextFileInfo();
            const QString name = prefix + entry.fileName();
            if (!walk.visit())
                return false;
            if (entry.fileName().startsWith(u'.')) {
                ++walk.hidden;
            } else if (path_links::isLink(entry.filePath())) {
                ++walk.links;
            } else if (entry.isDir()) {
                if (!walk.descend(depth + 1) ||
                    !enter(walk, entry.filePath(), name + u'/', depth + 1))
                    return false;
            } else if (entry.isFile()) {
                if (!walk.add(name, entry.size()))
                    return false;
            } else {
                ++walk.other;
            }
        }
        return walk.leave(prefix, before);
    }

    QString path_;
    bool open_{false};
};

#endif

bool plainName(const QString& name) {
    const auto parts = name.split(u'/');
    return !name.contains(QChar(0)) &&
           std::none_of(parts.cbegin(), parts.cend(),
                        [](const auto& part) { return part.isEmpty() || part.startsWith(u'.'); });
}

QJsonObject openFailure(const OpenResult result, const QString& name) {
    // Another entry took the place of the listed file: the listing is out of date.
    return result == OpenResult::Failed ? unreadable(name) : conflict();
}

QJsonObject list(const Bundle& bundle, const OwnerAtlasBundles::Limits& limits) {
    Walk walk{limits};
    if (!bundle.walk(walk))
        return walk.failure;
    std::sort(walk.files.begin(), walk.files.end(),
              [](const Entry& first, const Entry& second) { return first.name < second.name; });
    walk.emptyFolders.sort();
    // Hashed only now that the whole bundle is known to be within the limits.
    QJsonArray listed;
    qint64 total = 0;
    QByteArray buffer(256 * 1024, Qt::Uninitialized);
    for (const auto& entry : walk.files) {
        QFile file;
        qint64 size = 0;
        if (const auto result = bundle.open(entry.name, &file, &size); result != OpenResult::Opened)
            return openFailure(result, entry.name);
        QCryptographicHash digest(QCryptographicHash::Sha256);
        size = 0;
        while (true) {
            const qint64 count = file.read(buffer.data(), buffer.size());
            if (count < 0)
                return unreadable(entry.name);
            if (count == 0)
                break;
            size += count;
            total += count;
            if (!walk.fits(entry.name, size, total))
                return walk.failure;
            digest.addData(QByteArrayView(buffer.constData(), count));
        }
        listed.append(QJsonObject{{"name", entry.name},
                                  {"size", size},
                                  {"sha256", QString::fromLatin1(digest.result().toHex())}});
    }
    return {{"ok", true},
            {"files", listed},
            {"empty_folders", QJsonArray::fromStringList(walk.emptyFolders)},
            {"size", total},
            {"left_out",
             QJsonObject{{"links", walk.links}, {"hidden", walk.hidden}, {"other", walk.other}}}};
}

QJsonObject read(const Bundle& bundle, const QJsonArray& requested) {
    const auto invalid = [] {
        return failed("invalid_request", "The requested files do not fit one reply.");
    };
    if (requested.isEmpty() || requested.size() > OwnerAtlasBundles::maximumReadFiles)
        return invalid();
    qint64 total = 0;
    for (const auto& value : requested) {
        const auto file = value.toObject();
        const qint64 size = file.value("size").toInteger(-1);
        if (size < 0 || size > OwnerAtlasBundles::maximumReadBytes ||
            !plainName(file.value("name").toString()))
            return invalid();
        total += size;
    }
    if (total > OwnerAtlasBundles::maximumReadBytes)
        return invalid();
    QJsonArray contents;
    for (const auto& value : requested) {
        const auto wanted = value.toObject();
        const QString name = wanted.value("name").toString();
        const qint64 expected = wanted.value("size").toInteger();
        QFile file;
        qint64 size = 0;
        if (const auto result = bundle.open(name, &file, &size); result != OpenResult::Opened)
            return openFailure(result, name);
        const QByteArray bytes = size == expected ? file.read(expected + 1) : QByteArray{};
        if (size != expected || bytes.size() != expected ||
            QString::fromLatin1(
                QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) !=
                wanted.value("sha256").toString())
            return conflict();
        contents.append(QString::fromLatin1(bytes.toBase64()));
    }
    return {{"ok", true}, {"contents", contents}};
}

QJsonObject described(const AtlasDescriptor& atlas) {
    QJsonArray flows;
    for (const auto& flow : atlas.flows)
        flows.append(
            QJsonObject{{"id", flow.id}, {"title", flow.title}, {"screens", flow.screenCount}});
    return {{"path", atlas.relativePath},
            {"title", atlas.title.left(500)},
            {"description", atlas.description.left(2'000)},
            {"screens", int(atlas.screens.size())},
            {"flow_count", atlas.flowCount},
            {"flows", flows},
            {"size", atlas.size},
            {"modified", atlas.modified}};
}

QJsonObject find(const OwnerWorkspaceFiles& files, const QString& supplied,
                 const QJsonValue& manifest, const OwnerAtlasBundles::Limits& limits) {
    QJsonObject failure;
    const QString root = files.directory(supplied, &failure);
    if (root.isEmpty())
        return failure;
    bool truncated = false;
    QVector<AtlasDescriptor> found;
    if (manifest.isUndefined()) {
        found = AtlasIndex::scan(root, {}, &truncated);
    } else {
        // One bundle, for a result in the transcript that names its manifest.
        const QString path = files.checked(manifest.toString(), &failure);
        if (path.isEmpty())
            return failure;
        const auto atlas = AtlasIndex::readManifest(path, root);
        if (!atlas.path.isEmpty())
            found.append(atlas);
    }
    QJsonArray bundles;
    qsizetype bytes = 0;
    for (const auto& atlas : std::as_const(found)) {
        auto bundle = described(atlas);
        const auto encoded = [&bundle] {
            return QJsonDocument(bundle).toJson(QJsonDocument::Compact).size() + 1;
        };
        // One odd manifest must not take the place of all others: its flow names go first.
        if (encoded() > limits.foundBytes / 8)
            bundle.insert("flows", QJsonArray{});
        bytes += encoded();
        if (bytes > limits.foundBytes) {
            truncated = true;
            break;
        }
        bundles.append(bundle);
    }
    return {{"ok", true}, {"bundles", bundles}, {"truncated", truncated}};
}

} // namespace

bool OwnerAtlasBundles::handles(const QString& type) {
    return type == QStringLiteral("fs.find_bundles") || type == QStringLiteral("fs.list_bundle") ||
           type == QStringLiteral("fs.read_bundle");
}

QJsonObject OwnerAtlasBundles::run(const QStringList& roots, const QString& type,
                                   const QJsonObject& payload, const Limits& limits) {
    const OwnerWorkspaceFiles files(roots);
    const QString supplied = payload.value("path").toString();
    if (type == "fs.find_bundles")
        return find(files, supplied, payload.value("manifest"), limits);
    QJsonObject failure;
    const QString path = files.checked(supplied, &failure);
    if (path.isEmpty())
        return failure;
    if (!path.endsWith(QStringLiteral(".ketatlas"), Qt::CaseInsensitive))
        return failed("invalid_path", "Choose a .ketatlas folder.");
    if (files.resolvedInside(path) != path)
        return failed("linked", "This Atlas is reached through a link, which is not followed.");
    const Bundle bundle(files.outermostRoot(path), path);
    if (!bundle.isOpen())
        return bundle.denied() ? unreadable(QStringLiteral("This Atlas")) : notFound();
    if (type == "fs.list_bundle")
        return list(bundle, limits);
    if (type == "fs.read_bundle")
        return read(bundle, payload.value("files").toArray());
    return failed("unknown_operation", "Unknown file operation.");
}

} // namespace faifocode::daemon
