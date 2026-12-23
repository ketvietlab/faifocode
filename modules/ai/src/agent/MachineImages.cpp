#include "agent/MachineImages.h"

#include "agent/McpToolResultMedia.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QPointer>
#include <QTimer>

#include <utility>

namespace faifocode {
namespace {

// The daemon answers with a JPEG of at most 192 KiB and 1280 px a side; these only stop a
// machine that does not keep to it.
constexpr qsizetype maximumBytes = 1024 * 1024;
constexpr int maximumSide = 4096;
constexpr int readMilliseconds = 45'000;
constexpr int busyMilliseconds = 1'500;
constexpr int busyAttempts = 3;

QString reasonFor(const QString& code) {
    if (code == QLatin1String("media_unavailable"))
        return MachineImages::tr("The other computer cannot show this image.");
    if (code == QLatin1String("missing"))
        return MachineImages::tr("The image no longer exists on the other computer.");
    if (code == QLatin1String("permission_denied"))
        return MachineImages::tr("The other computer may not read this image.");
    if (code == QLatin1String("oversized") || code == QLatin1String("too_large"))
        return MachineImages::tr("The image is too large to show here.");
    if (code == QLatin1String("invalid_path") || code == QLatin1String("symlink_unsupported"))
        return MachineImages::tr("The image is outside the conversation's worktree.");
    if (code == QLatin1String("context_upgrade_required"))
        return MachineImages::tr("The agent moved to another worktree, so this image cannot be "
                                 "read over Relay.");
    if (code == QLatin1String("busy"))
        return MachineImages::tr("The other computer is busy. Open the conversation again.");
    if (code == QLatin1String("invalid_image"))
        return MachineImages::tr("The image is damaged.");
    if (code == QLatin1String("history_retention"))
        return MachineImages::tr("The image was removed from the history.");
    if (code == QLatin1String("source_unavailable"))
        return MachineImages::tr("The other computer did not keep this image.");
    if (code == QLatin1String("unknown_operation") || code == QLatin1String("unsupported") ||
        code == QLatin1String("unsupported_operation") ||
        code == QLatin1String("operation_not_allowed"))
        return MachineImages::tr("Update FaifoEngine on the other computer to see this image.");
    return {};
}

MachineImages::Image refused(const QString& reason) { return {{}, reason}; }

} // namespace

MachineImages::MachineImages(QObject* parent) : QObject(parent) {}

void MachineImages::setReader(Reader reader) { reader_ = std::move(reader); }

QString MachineImages::key(const QString& source) const { return scope_ + u'\n' + source; }

void MachineImages::setScope(const QString& scope) {
    if (scope == scope_)
        return;
    scope_ = scope;
    // Nothing of the conversation that was left is on screen any more, so all of it may make room.
    announced_ = announcedBefore_ = clock_;
    // What is still queued belongs to the conversation that was left; a file may change while
    // it is away, and a failure may have passed.
    for (const auto& [waitingKey, request] : std::exchange(waiting_, {}))
        entries_.remove(waitingKey);
    const auto keys = entries_.keys();
    for (const QString& entryKey : keys) {
        const Entry& entry = entries_[entryKey];
        if (entry.read == 0 && (entry.byPath || !entry.image.reason.isEmpty()))
            forget(entryKey);
    }
}

bool MachineImages::setRoot(const QString& root, const bool moved) {
    const QString clean = root.isEmpty() ? QString{} : QDir::cleanPath(root);
    if (clean == root_ && moved == moved_)
        return false;
    root_ = clean;
    moved_ = moved;
    // A relative path means another file now. A read in flight still answers for the old one.
    const auto keys = entries_.keys();
    for (const QString& entryKey : keys)
        if (entries_[entryKey].byPath)
            forget(entryKey);
    return true;
}

MachineImages::Image MachineImages::image(const QString& source) {
    const QString prefix = QString::fromLatin1(mcp_media::machineImagePrefix);
    const QString kind = source.mid(prefix.size()).section(u'/', 0, 0);
    const QString value = source.mid(prefix.size()).section(u'/', 1);
    if (!source.startsWith(prefix) || value.isEmpty())
        return refused(tr("Image unavailable"));
    if (kind == QLatin1String("omitted")) {
        const QString reason = reasonFor(value);
        return refused(reason.isEmpty() ? tr("Image unavailable") : reason);
    }
    const QString entryKey = key(source);
    if (const auto found = entries_.find(entryKey); found != entries_.end()) {
        found->used = ++clock_;
        return found->image;
    }
    Entry entry;
    entry.used = ++clock_;
    QJsonObject request;
    if (kind == QLatin1String("media")) {
        request.insert(QStringLiteral("media_ref"), QString(QStringLiteral("sha256:") + value));
    } else if (kind == QLatin1String("path")) {
        QString path = QString::fromUtf8(QByteArray::fromBase64(
            value.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
        entry.byPath = true;
        entry.name = path.section(u'/', -1);
        // Compared as text: the daemon checks links and folders on its own disk.
        if (path.startsWith(u'/')) {
            path = QDir::cleanPath(path);
            if (root_.isEmpty())
                return refused(tr("Relay does not read an image by its full path. Connect over "
                                  "SSH to see it."));
            if (!path.startsWith(root_ + u'/'))
                return refused(reasonFor(QStringLiteral("invalid_path")));
            path = path.mid(root_.size() + 1);
        } else if (moved_) {
            return refused(tr("The agent moved to another worktree, so it is not known which one "
                              "this image is from."));
        } else {
            path = QDir::cleanPath(path);
        }
        if (path.isEmpty() || path == QLatin1String(".") || path == QLatin1String("..") ||
            path.startsWith(QLatin1String("../")) || path.startsWith(u'~'))
            return refused(reasonFor(QStringLiteral("invalid_path")));
        request.insert(QStringLiteral("path"), path);
    } else {
        return refused(tr("Image unavailable"));
    }
    if (!makeRoom())
        return refused(tr("Too many images are shown at once."));
    entries_.insert(entryKey, entry);
    start(entryKey, request);
    return {};
}

void MachineImages::start(const QString& entryKey, const QJsonObject& request) {
    waiting_.enqueue({entryKey, request});
    if (std::exchange(pumping_, true))
        return;
    // The caller is drawing a row; the answer must not arrive inside its call.
    QMetaObject::invokeMethod(this, &MachineImages::pump, Qt::QueuedConnection);
}

void MachineImages::pump() {
    pumping_ = false;
    while (active_ < maximumReads && !waiting_.isEmpty()) {
        const auto next = waiting_.dequeue();
        const QString entryKey = next.first;
        const QJsonObject request = next.second;
        const auto entry = entries_.find(entryKey);
        if (entry == entries_.end())
            continue;
        const quint64 read = ++reads_;
        entry->read = read;
        ++entry->attempts;
        ++active_;
        // One answer counts, the machine's or the deadline's.
        const auto answered = std::make_shared<bool>(false);
        const auto done = [self = QPointer<MachineImages>(this), answered, entryKey, read,
                           request](const QJsonObject& reply, const QString& error) {
            if (!self || std::exchange(*answered, true))
                return;
            --self->active_;
            const auto current = self->entries_.find(entryKey);
            if (current != self->entries_.end() && current->read == read &&
                reply.value(QLatin1String("error_code")).toString() == QLatin1String("busy") &&
                current->attempts < busyAttempts) {
                QTimer::singleShot(busyMilliseconds, self, [self, entryKey, read, request] {
                    const auto waiting = self->entries_.constFind(entryKey);
                    if (waiting != self->entries_.cend() && waiting->read == read)
                        self->start(entryKey, request);
                });
            } else {
                self->finish(entryKey, read, reply, error);
            }
            self->pump();
        };
        if (!reader_) {
            done({}, tr("The other computer is not connected."));
            continue;
        }
        QTimer::singleShot(readMilliseconds, this,
                           [done] { done({}, tr("The other computer did not answer in time.")); });
        reader_(request, done);
    }
}

void MachineImages::finish(const QString& entryKey, const quint64 read, const QJsonObject& reply,
                           const QString& error) {
    const auto entry = entries_.find(entryKey);
    if (entry == entries_.end() || entry->read != read)
        return; // The conversation or the worktree changed meanwhile.
    entry->read = 0;
    const QString code = reply.value(QLatin1String("error_code")).toString();
    QString reason = reasonFor(code.isEmpty() ? error : code);
    if (reason.isEmpty() &&
        (!error.isEmpty() || !code.isEmpty() || !reply.value(QLatin1String("ok")).toBool())) {
        entry->transient = code.isEmpty();
        reason = error.isEmpty() ? tr("The other computer cannot show this image.") : error;
    }
    if (reason.isEmpty())
        reason = store(entryKey, reply, &*entry);
    entry->image.reason = reason;
    announce();
}

QString MachineImages::store(const QString& entryKey, const QJsonObject& reply, Entry* entry) {
    const QString damaged = tr("The other computer sent a damaged image.");
    const QString data = reply.value(QLatin1String("data")).toString();
    if (data.isEmpty() || data.size() > maximumBytes * 4 / 3 + 4)
        return damaged;
    const auto decoded = QByteArray::fromBase64Encoding(
        data.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals |
                             QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded)
        return damaged;
    const QByteArray& bytes = decoded.decoded;
    const QString extension = bytes.startsWith("\xff\xd8\xff")        ? QStringLiteral("jpg")
                              : bytes.startsWith("\x89PNG\r\n\x1a\n") ? QStringLiteral("png")
                                                                      : QString{};
    if (extension.isEmpty())
        return damaged;
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    const QSize size = reader.size();
    if (size.isEmpty() || size.width() > maximumSide || size.height() > maximumSide ||
        reader.read().isNull())
        return damaged;
    // QTemporaryDir is readable by this user only and goes away with the window.
    if (!folder_)
        folder_ = std::make_unique<QTemporaryDir>();
    const QString path = folder_->filePath(
        QString::fromLatin1(
            QCryptographicHash::hash((entryKey + u'\n' + QString::number(++clock_)).toUtf8(),
                                     QCryptographicHash::Sha256)
                .toHex()) +
        u'.' + extension);
    QFile file(path);
    if (!folder_->isValid() || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        file.write(bytes) != bytes.size() || !file.flush())
        return tr("The image could not be kept on this computer.");
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    entry->image.file = QUrl::fromLocalFile(path);
    keyByFile_.insert(path, entryKey);
    return {};
}

QString MachineImages::name(const QUrl& source) const {
    QString entryKey;
    if (source.isLocalFile())
        entryKey = keyByFile_.value(source.toLocalFile());
    else
        entryKey = key(source.toString());
    return entries_.value(entryKey).name;
}

bool MachineImages::owns(const QUrl& file) const {
    return file.isLocalFile() && keyByFile_.contains(file.toLocalFile());
}

void MachineImages::retry() {
    bool any = false;
    const auto keys = entries_.keys();
    for (const QString& entryKey : keys) {
        if (entries_[entryKey].transient) {
            forget(entryKey);
            any = true;
        }
    }
    // The rows ask again when they draw.
    if (any)
        announce();
}

void MachineImages::forget(const QString& entryKey) {
    const Entry entry = entries_.take(entryKey);
    if (entry.image.file.isEmpty())
        return;
    const QString path = entry.image.file.toLocalFile();
    keyByFile_.remove(path);
    QFile::remove(path);
}

bool MachineImages::makeRoom() {
    while (entries_.size() >= maximumKept) {
        auto oldest = entries_.cend();
        // Dropping an image a row still shows would only have that row load it again, without end.
        for (auto it = entries_.cbegin(); it != entries_.cend(); ++it)
            if (!it->image.loading() && it->used <= announcedBefore_ &&
                (oldest == entries_.cend() || it->used < oldest->used))
                oldest = it;
        if (oldest == entries_.cend())
            return false;
        forget(QString(oldest.key()));
    }
    return true;
}

void MachineImages::announce() {
    announcedBefore_ = std::exchange(announced_, clock_);
    emit changed();
}

} // namespace faifocode
