#include "app/TranscriptFileType.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QMimeType>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QUrl>

namespace faifocode {
namespace {

bool isNonTextFormat(const QMimeType& type) {
    // SVG and other text-encoded media still belong in their platform viewer.
    const QString name = type.name();
    if (name.startsWith("image/") || name.startsWith("audio/") || name.startsWith("video/"))
        return true;
    return type.isValid() && !type.isDefault() && name != "application/x-zerosize" &&
           !type.inherits("text/plain");
}

// "/C:/…", the path of a file URL, names drive C on Windows, not a folder of the current drive.
QString fromRootedDrive(QString path) {
#ifdef Q_OS_WIN
    if (path.size() > 3 && path.at(0) == u'/' && path.at(1).isLetter() && path.at(2) == u':' &&
        path.at(3) == u'/')
        path.remove(0, 1);
#endif
    return path;
}

} // namespace

bool isTranscriptTextFile(const QString& path) {
    if (!QFileInfo(path).isFile())
        return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    // Bounded sniffing keeps activation independent of the full document size.
    const QByteArray sample = file.read(8192);
    return file.error() == QFileDevice::NoError && isTranscriptText(path, sample);
}

bool isTranscriptText(const QString& name, const QByteArray& sample) {
    const QMimeDatabase database;
    if (isNonTextFormat(database.mimeTypeForFile(name, QMimeDatabase::MatchExtension)))
        return false;
    if (sample.isEmpty())
        return true;

    // BOM-marked Unicode is text even though its byte representation contains NULs.
    const auto encoding = QStringConverter::encodingForData(sample);
    if (encoding && *encoding != QStringConverter::Utf8) {
        QStringDecoder decoder(*encoding);
        const QString text = decoder(sample);
        return !decoder.hasError() && !text.contains(QChar::Null);
    }
    if (isNonTextFormat(database.mimeTypeForData(sample)))
        return false;
    for (const unsigned char byte : sample) {
        if (byte < 0x20 && byte != '\t' && byte != '\n' && byte != '\r' && byte != '\f')
            return false;
    }
    return true;
}

TranscriptFileLocation transcriptFileLocation(const QString& link) {
    static const QRegularExpression position(QStringLiteral(R"(^(.+?):(\d+)(?::\d+)?$)"));
    const auto match = position.match(link);
    const auto decode = [](const QString& value) {
        const QUrl url(value);
        if (url.isLocalFile())
            return url.toLocalFile();
        // A drive path, a letter, ':' and a separator but not "://", is not a URL with a scheme.
        // Only Windows finds it absolute.
        static const QRegularExpression drivePath(QStringLiteral(R"(\A[A-Za-z]:(?!//)[\\/])"));
        if (drivePath.match(value).hasMatch() && QDir::isAbsolutePath(value))
            return QUrl::fromPercentEncoding(value.toUtf8());
        return url.scheme().isEmpty() ? url.path(QUrl::FullyDecoded) : QString{};
    };
    if (match.hasMatch()) {
        const auto path = fromRootedDrive(decode(match.captured(1)));
        if (!path.isEmpty())
            return {path, match.captured(2).toInt()};
    }
    return {fromRootedDrive(decode(link)), 0};
}

TranscriptFileAction transcriptFileAction(const QString& path) {
    const QFileInfo info(path);
    if (!info.exists())
        return TranscriptFileAction::Missing;
    // Text, scripts included, opens in the editor, where nothing runs.
    if (isTranscriptTextFile(path))
        return TranscriptFileAction::Edit;
    if (info.isDir() || info.isBundle() || info.isExecutable())
        return TranscriptFileAction::Reveal;
    const QString type = QMimeDatabase().mimeTypeForFile(path).name();
    if (type.startsWith("image/") || type.startsWith("audio/") || type.startsWith("video/") ||
        type == "application/pdf")
        return TranscriptFileAction::View;
    return TranscriptFileAction::Reveal;
}

TranscriptUrlAction transcriptUrlAction(const QUrl& url) {
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || isRemoteFileLink(url.toString()))
        return TranscriptUrlAction::Refuse;
    if (scheme == "http" || scheme == "https" || scheme == "mailto")
        return TranscriptUrlAction::Open;
    return TranscriptUrlAction::Confirm;
}

bool isRemoteFileLink(const QString& link) {
    if (link.startsWith("//") || link.startsWith("\\\\"))
        return true;
    const QUrl url(link);
    return url.scheme().compare("file", Qt::CaseInsensitive) == 0 && !url.host().isEmpty() &&
           url.host().compare("localhost", Qt::CaseInsensitive) != 0;
}

} // namespace faifocode
