#include "agent/McpToolResultMedia.h"

#include "agent/TranscriptNormalizer.h"

#include "DaemonClient.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

#if defined(Q_OS_UNIX)
#include <unistd.h>
#endif

namespace faifocode::mcp_media {
namespace {

constexpr qsizetype maximumSummaryCharacters = 160;

QString extensionFor(const QString& mimeType, const QByteArray& bytes) {
    if (mimeType == QStringLiteral("image/png") && bytes.startsWith("\x89PNG\r\n\x1a\n"))
        return QStringLiteral("png");
    if ((mimeType == QStringLiteral("image/jpeg") || mimeType == QStringLiteral("image/jpg")) &&
        bytes.startsWith("\xff\xd8\xff"))
        return QStringLiteral("jpg");
    return {};
}

void appendScalars(const QJsonObject& object, const QString& prefix, QStringList& parts) {
    for (auto it = object.begin(); it != object.end(); ++it) {
        const QString key = it.key();
        if (key.endsWith(QStringLiteral("Id")) || key.endsWith(QStringLiteral("Ref")) ||
            TranscriptSanitizer::isSensitiveKey(key))
            continue;
        const QString name = prefix.isEmpty() ? key : prefix + QLatin1Char('.') + key;
        const QJsonValue value = it.value();
        if (value.isString())
            parts.append(name + QLatin1Char('=') + TranscriptSanitizer::text(value.toString()));
        else if (value.isDouble() || value.isBool())
            parts.append(name + QLatin1Char('=') + value.toVariant().toString());
        else if (value.isObject() && prefix.isEmpty())
            appendScalars(value.toObject(), name, parts);
    }
}

// The hash in "sha256:<64 lowercase hex digits>", or nothing.
QString mediaHash(const QJsonObject& block) {
    const QString reference = block.value(QStringLiteral("media_ref")).toString();
    if (!reference.startsWith(QStringLiteral("sha256:")))
        return {};
    const QString hex = reference.mid(7);
    if (hex.size() != 64 || !std::all_of(hex.cbegin(), hex.cend(), [](const QChar character) {
            return (character >= QLatin1Char('0') && character <= QLatin1Char('9')) ||
                   (character >= QLatin1Char('a') && character <= QLatin1Char('f'));
        }))
        return {};
    return hex;
}

// {type:"image", media_ref:"sha256:<hex>", mime, bytes} written by the daemon media store.
QString resolveMediaRef(const QJsonObject& block, const QString& mediaDirectory) {
    const QString hex = mediaHash(block);
    if (hex.isEmpty())
        return {};
    const QString mime = block.value(QStringLiteral("mime")).toString();
    const QString extension = mime == QStringLiteral("image/png")    ? QStringLiteral("png")
                              : mime == QStringLiteral("image/jpeg") ? QStringLiteral("jpg")
                                                                     : QString();
    if (extension.isEmpty())
        return {};
    const QFileInfo file(QDir(mediaDirectory).filePath(hex + QLatin1Char('.') + extension));
    const qint64 expected = block.value(QStringLiteral("bytes")).toInteger(-1);
    if (!file.isFile() || file.isSymLink() || file.size() > maximumImageBytes ||
        (expected >= 0 && file.size() != expected))
        return {};
#if defined(Q_OS_UNIX)
    if (file.ownerId() != ::getuid())
        return {};
#endif
    // Windows has no uid. The cache directory is under the user's profile, whose ACL already
    // limits writers to the user and administrators, so there is no ownership check to make.
    return QUrl::fromLocalFile(file.absoluteFilePath()).toString();
}

} // namespace

QString directory() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("transcript-media"));
}

QString daemonMediaDirectory() {
    // The daemon's McpMediaStore lives next to its journal (McpMediaStore::directoryForJournal).
    return QFileInfo(remote::DaemonClient::defaultStatePath())
        .absoluteDir()
        .filePath(QStringLiteral("media"));
}

QVariantList messageImages(const QJsonArray& blocks, const QString& mediaDirectory) {
    QVariantList images;
    for (const QJsonValue& value : blocks) {
        const QJsonObject block = value.toObject();
        if (block.value(QStringLiteral("type")).toString() != QStringLiteral("image"))
            continue;
        const QString url = resolveMediaRef(block, mediaDirectory);
        if (!url.isEmpty() && !images.contains(url))
            images.append(url);
    }
    return images;
}

QString machineImageSource(const QString& path) {
    return QLatin1String(machineImagePrefix) + QStringLiteral("path/") +
           QString::fromLatin1(path.toUtf8().toBase64(QByteArray::Base64UrlEncoding |
                                                      QByteArray::OmitTrailingEquals));
}

QVariantList messageImages(const QJsonArray& blocks, const Machine machine) {
    if (machine == Machine::This)
        return messageImages(blocks);
    QVariantList images;
    for (const QJsonValue& value : blocks) {
        const QJsonObject block = value.toObject();
        const QString hex = mediaHash(block);
        const QString source = QLatin1String(machineImagePrefix) + QStringLiteral("media/") + hex;
        if (block.value(QStringLiteral("type")).toString() == QStringLiteral("image") &&
            !hex.isEmpty() && !images.contains(source))
            images.append(source);
    }
    return images;
}

QVariantList materializeImages(const QJsonObject& result, const Machine machine) {
    if (machine == Machine::This)
        return materializeImages(result);
    static const QSet<QString> reasons{QStringLiteral("source_unavailable"),
                                       QStringLiteral("too_large"), QStringLiteral("invalid_image"),
                                       QStringLiteral("history_retention")};
    QVariantList images;
    QJsonArray inlined;
    for (const QJsonValue& value : result.value(QStringLiteral("content")).toArray()) {
        if (images.size() >= maximumImagesPerCall)
            return images;
        const QJsonObject block = value.toObject();
        if (block.value(QStringLiteral("type")).toString() != QStringLiteral("image"))
            continue;
        QString source;
        if (block.value(QStringLiteral("omitted")).toBool()) {
            const QString reason = block.value(QStringLiteral("reason")).toString();
            source = QStringLiteral("omitted/") +
                     (reasons.contains(reason) ? reason : QStringLiteral("source_unavailable"));
        } else if (block.contains(QStringLiteral("media_ref"))) {
            const QString hex = mediaHash(block);
            source = hex.isEmpty() ? QStringLiteral("omitted/source_unavailable")
                                   : QStringLiteral("media/") + hex;
        } else {
            // Pixels that came with the row need nothing from the machine.
            inlined.append(block);
            continue;
        }
        source.prepend(QLatin1String(machineImagePrefix));
        if (!images.contains(source))
            images.append(source);
    }
    if (!inlined.isEmpty())
        images.append(materializeImages({{QStringLiteral("content"), inlined}}));
    return images.mid(0, maximumImagesPerCall);
}

QVariantList materializeImages(const QJsonObject& result, const QString& targetDirectory,
                               const QString& mediaDirectory) {
    QVariantList images;
    const QJsonArray content = result.value(QStringLiteral("content")).toArray();
    for (const QJsonValue& value : content) {
        if (images.size() >= maximumImagesPerCall)
            break;
        const QJsonObject block = value.toObject();
        if (block.value(QStringLiteral("type")).toString() != QStringLiteral("image"))
            continue;
        // History retention removed the pixels (ADR 0099): keep the slot, like pruned media.
        if (block.value(QStringLiteral("omitted")).toBool() &&
            block.value(QStringLiteral("reason")).toString() ==
                QStringLiteral("history_retention")) {
            images.append(QLatin1String(unavailableSourcePrefix) + QString::number(images.size()));
            continue;
        }
        if (block.contains(QStringLiteral("media_ref"))) {
            QString url = resolveMediaRef(block, mediaDirectory);
            // Pruned or unreadable media keeps its slot so the gallery shows a placeholder.
            if (url.isEmpty())
                url = QLatin1String(unavailableSourcePrefix) + QString::number(images.size());
            if (!images.contains(url))
                images.append(url);
            continue;
        }
        const QString data = block.value(QStringLiteral("data")).toString();
        if (data.isEmpty() || data.size() > (maximumImageBytes / 3 + 1) * 4)
            continue;
        const auto decoded = QByteArray::fromBase64Encoding(
            data.toLatin1(), QByteArray::Base64Encoding | QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded || decoded.decoded.isEmpty() || decoded.decoded.size() > maximumImageBytes)
            continue;
        const QString extension =
            extensionFor(block.value(QStringLiteral("mimeType")).toString(), decoded.decoded);
        if (extension.isEmpty())
            continue;
        const QDir target(targetDirectory);
        if (!target.mkpath(QStringLiteral(".")))
            continue;
        QFile::setPermissions(target.absolutePath(), QFileDevice::ReadOwner |
                                                         QFileDevice::WriteOwner |
                                                         QFileDevice::ExeOwner);
        const QString name =
            QString::fromLatin1(
                QCryptographicHash::hash(decoded.decoded, QCryptographicHash::Sha256).toHex()) +
            QLatin1Char('.') + extension;
        const QString path = target.absoluteFilePath(name);
        if (!QFileInfo::exists(path)) {
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly))
                continue;
            file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
            if (file.write(decoded.decoded) != decoded.decoded.size() || !file.commit())
                continue;
        }
        const QString url = QUrl::fromLocalFile(path).toString();
        if (!images.contains(url))
            images.append(url);
    }
    return images;
}

QString argumentSummary(const QJsonValue& arguments) {
    QStringList parts;
    appendScalars(arguments.toObject(), {}, parts);
    QString summary = parts.join(QStringLiteral(" · "));
    if (summary.size() > maximumSummaryCharacters)
        summary = summary.left(maximumSummaryCharacters - 1) + QChar(0x2026);
    return summary;
}

} // namespace faifocode::mcp_media
