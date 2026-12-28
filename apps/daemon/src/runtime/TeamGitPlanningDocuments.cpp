// SPDX-License-Identifier: MPL-2.0
#include "runtime/TeamGit.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QStringDecoder>

namespace faifocode::daemon::team_git {
namespace {

constexpr qint64 maximumDocumentBytes = 24 * 1024;

bool allowedPath(const QString& path) {
    static const QRegularExpression document(
        R"(\A(?:docs|specs|openspec)/(?:[\p{L}\p{N}_-][\p{L}\p{N}._ -]*/)*[\p{L}\p{N}_-][\p{L}\p{N}._ -]*\.md\z)");
    return path.size() <= 240 && document.match(path).hasMatch() && QDir::cleanPath(path) == path;
}

// Check each named component, including symlinks that point at missing files.
bool safePath(const QString& root, const QString& relative, const bool source) {
    auto path = root;
    const auto components = relative.split(u'/');
    for (qsizetype index = 0; index < components.size(); ++index) {
        path += u'/' + components[index];
        const QFileInfo entry(path);
        if (entry.isSymLink())
            return false;
        if (!entry.exists())
            return !source;
        if (index == components.size() - 1)
            return source && entry.isFile() && entry.canonicalFilePath() == path;
        if (!entry.isDir() || entry.canonicalFilePath() != path)
            return false;
    }
    return false;
}

} // namespace

PlanningDocuments readPlanningDocuments(const QString& checkout, const QJsonArray& paths) {
    if (paths.isEmpty())
        return {};
    const auto root = QFileInfo(checkout).canonicalFilePath();
    if (root.isEmpty() || paths.size() > 6)
        return {.error = QStringLiteral(
                    "Choose up to six documents from the source Planning checkout.")};
    PlanningDocuments result;
    QSet<QString> names;
    for (const auto& value : paths) {
        const auto name = value.toString();
        const auto folded = name.normalized(QString::NormalizationForm_C).toCaseFolded();
        if (!allowedPath(name) || names.contains(folded) || !safePath(root, name, true))
            return {.error = QStringLiteral("Choose distinct Markdown files under docs, specs or "
                                            "openspec. Check this path: %1")
                                 .arg(name.left(240))};
        QFile file(QDir(root).filePath(name));
        if (!file.open(QIODevice::ReadOnly))
            return {.error = QStringLiteral("Could not read %1.").arg(name)};
        const auto bytes = file.read(maximumDocumentBytes + 1);
        QStringDecoder decoder(QStringDecoder::Utf8);
        const QString decoded = decoder(bytes);
        if (bytes.size() > maximumDocumentBytes || file.error() != QFileDevice::NoError ||
            decoded.contains(QChar::Null) || decoder.hasError())
            return {.error = QStringLiteral("%1 must be a UTF-8 text document of at most 24 KiB.")
                                 .arg(name)};
        names.insert(folded);
        result.files.insert(name, bytes);
    }
    return result;
}

QString carryPlanningDocuments(const QString& checkout, const PlanningDocuments& documents) {
    if (documents.files.isEmpty())
        return {};
    const auto root = QFileInfo(checkout).canonicalFilePath();
    if (root.isEmpty())
        return QStringLiteral("The destination checkout disappeared.");
    for (auto it = documents.files.cbegin(); it != documents.files.cend(); ++it)
        if (!safePath(root, it.key(), false))
            return QStringLiteral("A destination file already uses the path %1. Remove it from the "
                                  "selection or use a clean start.")
                .arg(it.key());
    for (auto it = documents.files.cbegin(); it != documents.files.cend(); ++it) {
        const auto path = QDir(root).filePath(it.key());
        QFile file(path);
        if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !safePath(root, it.key(), false) ||
            !file.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
            file.write(it.value()) != it.value().size() || !file.flush())
            return QStringLiteral("Could not copy %1. The source and any files written to the "
                                  "destination were kept.")
                .arg(it.key());
    }
    return {};
}

} // namespace faifocode::daemon::team_git
