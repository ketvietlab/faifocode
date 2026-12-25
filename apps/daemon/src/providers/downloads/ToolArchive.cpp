#include "providers/downloads/ToolArchive.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <zlib.h>

#include <algorithm>
#include <array>

namespace faifocode::daemon::downloads {
namespace {

constexpr int blockSize = 512;
constexpr qint64 maximumHeaderData = 64 * 1024;

class GzipStream final {
  public:
    explicit GzipStream(const QString& path) : file_(path) {}
    ~GzipStream() {
        if (ready_)
            inflateEnd(&stream_);
    }
    [[nodiscard]] bool open() {
        // 16 + MAX_WBITS: a gzip wrapper, whose CRC zlib then checks.
        ready_ = file_.open(QIODevice::ReadOnly) && inflateInit2(&stream_, 16 + MAX_WBITS) == Z_OK;
        return ready_;
    }
    // Fills `data` completely; false at the end of the stream or on damaged input.
    [[nodiscard]] bool read(char* data, qint64 size) {
        while (size > 0) {
            if (stream_.avail_in == 0) {
                const qint64 count = file_.read(input_.data(), qint64(input_.size()));
                if (count <= 0)
                    return false;
                stream_.next_in = reinterpret_cast<Bytef*>(input_.data());
                stream_.avail_in = static_cast<uInt>(count);
            }
            const auto wanted = static_cast<uInt>(std::min<qint64>(size, 1 << 30));
            stream_.next_out = reinterpret_cast<Bytef*>(data);
            stream_.avail_out = wanted;
            const int result = inflate(&stream_, Z_NO_FLUSH);
            const uInt produced = wanted - stream_.avail_out;
            data += produced;
            size -= produced;
            if (result == Z_STREAM_END) {
                // A gzip file may be several streams one after another.
                if (size > 0 && (stream_.avail_in > 0 || !file_.atEnd())) {
                    if (inflateReset(&stream_) != Z_OK)
                        return false;
                    continue;
                }
                return size == 0;
            }
            if (result != Z_OK && !(result == Z_BUF_ERROR && stream_.avail_in == 0))
                return false;
        }
        return true;
    }

  private:
    QFile file_;
    z_stream stream_{};
    std::array<char, 64 * 1024> input_{};
    bool ready_{false};
};

QByteArray field(const char* header, const int offset, const int length) {
    const QByteArray raw(header + offset, length);
    const qsizetype end = raw.indexOf('\0');
    return end < 0 ? raw : raw.left(end);
}

bool number(const char* header, const int offset, const int length, qint64* value) {
    const auto first = static_cast<unsigned char>(header[offset]);
    if (first & 0x80) { // GNU base-256, for files past 8 GiB: larger than any listed size.
        return false;
    }
    const QByteArray text = field(header, offset, length).trimmed();
    bool ok = false;
    *value = text.isEmpty() ? 0 : text.toLongLong(&ok, 8);
    return text.isEmpty() || (ok && *value >= 0);
}

bool checksumMatches(const char* header) {
    qint64 expected = 0;
    if (!number(header, 148, 8, &expected))
        return false;
    qint64 sum = 0;
    for (int i = 0; i < blockSize; ++i)
        sum += (i >= 148 && i < 156) ? ' ' : static_cast<unsigned char>(header[i]);
    return sum == expected;
}

// The entry name as a relative path under the destination, empty when it may not be used.
QString safeName(QByteArray raw, const int strip, bool* skipped) {
    *skipped = false;
    while (raw.startsWith("./"))
        raw.remove(0, 2);
    const QString name = QString::fromUtf8(raw);
    if (name.isEmpty() || name.toUtf8() != raw || name.startsWith(u'/') || name.contains(u'\\') ||
        name.contains(u':'))
        return {};
    QStringList parts = name.split(u'/', Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        // Windows drops a trailing dot or space, so such a name would alias another.
        if (part == QStringLiteral(".") || part == QStringLiteral("..") || part.endsWith(u'.') ||
            part.endsWith(u' '))
            return {};
    }
    if (parts.size() <= strip) {
        *skipped = true;
        return {};
    }
    parts.remove(0, strip);
    return parts.join(u'/');
}

bool parentIsPlain(const QString& root, const QString& name) {
    const QStringList parts = name.split(u'/');
    QString path = root;
    for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
        path += u'/' + parts.at(i);
        const QFileInfo info(path);
        if (info.isSymLink() || (info.exists() && !info.isDir()))
            return false;
    }
    return true;
}

// The records of a pax extended header: "<length> <key>=<value>\n".
bool paxValues(const QByteArray& data, QByteArray* path, QByteArray* linkPath, qint64* size) {
    qsizetype offset = 0;
    while (offset < data.size()) {
        const qsizetype space = data.indexOf(' ', offset);
        bool ok = false;
        const qsizetype length = space < 0 ? 0 : data.mid(offset, space - offset).toLongLong(&ok);
        if (!ok || length <= space - offset + 1 || length > data.size() - offset)
            return false;
        const QByteArray record = data.mid(space + 1, offset + length - space - 2);
        const qsizetype equals = record.indexOf('=');
        const QByteArray key = record.left(equals);
        const QByteArray value = record.mid(equals + 1);
        if (key == "path")
            *path = value;
        else if (key == "linkpath")
            *linkPath = value;
        else if (key == "size") {
            *size = value.toLongLong(&ok);
            if (!ok || *size < 0)
                return false;
        }
        offset += length;
    }
    return true;
}

} // namespace

bool extractTarGz(const QString& archive, const QString& destination, const ExtractOptions& options,
                  QString* error) {
    const auto fail = [error](const QString& message) {
        *error = message;
        return false;
    };
    GzipStream stream(archive);
    if (!stream.open())
        return fail(QStringLiteral("the archive cannot be opened"));
    if (!QDir().mkpath(destination))
        return fail(QStringLiteral("the folder to unpack into cannot be created"));
    const QString root = QFileInfo(destination).canonicalFilePath();
    const QString damaged = QStringLiteral("the archive is damaged or cut short");

    std::array<char, blockSize> header{};
    std::array<char, 64 * 1024> buffer{};
    const auto skip = [&stream, &buffer](qint64 bytes) {
        while (bytes > 0) {
            const qint64 count = std::min<qint64>(bytes, qint64(buffer.size()));
            if (!stream.read(buffer.data(), count))
                return false;
            bytes -= count;
        }
        return true;
    };
    QByteArray longName;
    QByteArray longLink;
    qint64 longSize = -1;
    qint64 total = 0;
    QStringList links;
    for (int entries = 0;; ++entries) {
        if (options.cancelled && options.cancelled->load())
            return fail(QStringLiteral("unpacking was stopped"));
        if (!stream.read(header.data(), blockSize))
            return fail(damaged);
        if (std::all_of(header.begin(), header.end(), [](char byte) { return byte == 0; }))
            break;
        if (entries >= options.maximumEntries)
            return fail(QStringLiteral("the archive holds too many entries"));
        qint64 size = 0;
        qint64 mode = 0;
        if (!checksumMatches(header.data()) || !number(header.data(), 124, 12, &size) ||
            !number(header.data(), 100, 8, &mode))
            return fail(damaged);
        const char type = header[156];
        if (type == 'x' || type == 'g' || type == 'L' || type == 'K') {
            if (size > maximumHeaderData)
                return fail(damaged);
            QByteArray data(size, '\0');
            if (!stream.read(data.data(), size) ||
                !skip((blockSize - size % blockSize) % blockSize))
                return fail(damaged);
            if (type == 'x' && !paxValues(data, &longName, &longLink, &longSize))
                return fail(damaged);
            if (type == 'L')
                longName = data.left(data.indexOf('\0'));
            if (type == 'K')
                longLink = data.left(data.indexOf('\0'));
            continue;
        }
        QByteArray rawName = longName;
        if (rawName.isEmpty()) {
            rawName = field(header.data(), 0, 100);
            const QByteArray prefix = field(header.data(), 345, 155);
            if (field(header.data(), 257, 6).startsWith("ustar") && !prefix.isEmpty())
                rawName = prefix + '/' + rawName;
        }
        const QByteArray rawLink = longLink.isEmpty() ? field(header.data(), 157, 100) : longLink;
        if (longSize >= 0)
            size = longSize;
        longName.clear();
        longLink.clear();
        longSize = -1;
        const qint64 padding = (blockSize - size % blockSize) % blockSize;
        const bool directory = type == '5';
        if (directory && rawName.endsWith('/'))
            rawName.chop(1);
        bool skipped = false;
        const QString name = safeName(rawName, options.stripComponents, &skipped);
        if (skipped) {
            if (!skip(size + padding))
                return fail(damaged);
            continue;
        }
        if (name.isEmpty())
            return fail(QStringLiteral("the archive holds a path outside its folder"));
        if (!parentIsPlain(root, name))
            return fail(QStringLiteral("the archive writes through a link"));
        const QString path = root + u'/' + name;
        const QFileInfo existing(path);
        if (directory) {
            if (existing.isSymLink() || !QDir().mkpath(path))
                return fail(QStringLiteral("a folder cannot be created"));
            if (!skip(size + padding))
                return fail(damaged);
            continue;
        }
        if (existing.exists() || existing.isSymLink())
            return fail(QStringLiteral("the archive names one file twice"));
        if (!QDir().mkpath(existing.absolutePath()))
            return fail(QStringLiteral("a folder cannot be created"));
        if (type == '2') {
#if defined(Q_OS_WIN)
            return fail(QStringLiteral("the archive holds a link"));
#else
            const QString target = QString::fromUtf8(rawLink);
            if (target.isEmpty() || QDir::isAbsolutePath(target) || !QFile::link(target, path))
                return fail(QStringLiteral("the archive holds a link outside its folder"));
            links.append(path);
            continue;
#endif
        }
        if (type != '0' && type != '\0' && type != '7')
            return fail(QStringLiteral("the archive holds a hard link or a special file"));
        if (size > options.maximumBytes - total)
            return fail(QStringLiteral("the archive unpacks to more than the list allows"));
        total += size;
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return fail(QStringLiteral("a file cannot be written: %1").arg(file.errorString()));
        for (qint64 left = size; left > 0;) {
            const qint64 count = std::min<qint64>(left, qint64(buffer.size()));
            if (!stream.read(buffer.data(), count))
                return fail(damaged);
            if (file.write(buffer.data(), count) != count)
                return fail(QStringLiteral("a file cannot be written: %1").arg(file.errorString()));
            left -= count;
        }
        if (!file.flush())
            return fail(QStringLiteral("a file cannot be written: %1").arg(file.errorString()));
        QFile::Permissions permissions = QFile::ReadOwner | QFile::WriteOwner;
        if (mode & 0111)
            permissions |= QFile::ExeOwner;
        file.close();
        if (!file.setPermissions(permissions))
            return fail(QStringLiteral("a file's permissions cannot be set"));
        if (!skip(padding))
            return fail(damaged);
    }
    // Checked once everything exists: a chain of links can leave the folder although each link's
    // text does not.
    for (const QString& link : std::as_const(links)) {
        const QString target = QFileInfo(link).canonicalFilePath();
        if (!target.startsWith(root + u'/'))
            return fail(QStringLiteral("the archive holds a link outside its folder"));
    }
    return true;
}

} // namespace faifocode::daemon::downloads
