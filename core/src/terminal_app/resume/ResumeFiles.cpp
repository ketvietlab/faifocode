#include "terminal_app/resume/ResumeFiles.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>
#include <optional>

#ifdef Q_OS_MACOS
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace faifocode {
namespace {

constexpr int formatVersion = 1;
constexpr auto layoutName = "windows.json";
constexpr auto restoringName = "restoring";
// The keys and brackets around a text of the largest size.
constexpr qsizetype envelopeBytes = 1024;

constexpr QFileDevice::Permissions privateFile = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
constexpr QFileDevice::Permissions privateFolder = privateFile | QFileDevice::ExeOwner;
constexpr QFileDevice::Permissions forOthers = QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                                               QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                               QFileDevice::WriteOther | QFileDevice::ExeOther;

// Time Machine would keep text that the user has deleted here.
void leaveOutOfBackups(const QString& directory) {
#ifdef Q_OS_MACOS
    const QByteArray path = QFile::encodeName(directory);
    if (CFURLRef url = CFURLCreateFromFileSystemRepresentation(
            nullptr, reinterpret_cast<const UInt8*>(path.constData()), path.size(), true)) {
        CFURLSetResourcePropertyForKey(url, kCFURLIsExcludedFromBackupKey, kCFBooleanTrue, nullptr);
        CFRelease(url);
    }
#else
    Q_UNUSED(directory)
#endif
}

// Nothing when there is no such file, and an empty object when it is damaged or too large.
std::optional<QJsonObject> readObject(const QString& path, const qsizetype maximumBytes) {
    QFile file(path);
    if (!file.exists())
        return std::nullopt;
    if (!file.open(QIODevice::ReadOnly))
        return QJsonObject();
    const QByteArray content = file.read(maximumBytes + 1);
    return content.size() > maximumBytes ? QJsonObject()
                                         : QJsonDocument::fromJson(content).object();
}

} // namespace

ResumeFiles::ResumeFiles(const QString& directory)
    : directory_(QDir::cleanPath(directory)), lock_(directory_ + QStringLiteral(".lock")) {
    lock_.setStaleLockTime(0); // The app runs for days; only a process that is gone gives it up.
}

QString ResumeFiles::defaultDirectory() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("resume"));
}

QString ResumeFiles::newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

qsizetype ResumeFiles::textLimit(const qsizetype terminals) {
    return std::min(maximumTextBytes, maximumTotalBytes / std::max<qsizetype>(1, terminals));
}

bool ResumeFiles::lock() {
    return lock_.isLocked() ||
           (QDir().mkpath(QFileInfo(directory_).absolutePath()) && lock_.tryLock());
}

ResumeFiles::Layout ResumeFiles::readLayout() const {
    Layout layout;
    const auto root = readObject(path(QLatin1StringView(layoutName)), maximumLayoutBytes);
    if (!root)
        return layout;
    layout.result = Result::Damaged;
    const double version = root->value(QStringLiteral("version")).toDouble();
    if (version > formatVersion)
        layout.result = Result::Newer;
    if (version != formatVersion)
        return layout;
    layout.arrangement = TerminalArrangement::fromJson(*root);
    if (layout.arrangement.windows.isEmpty())
        return layout;
    layout.result = Result::Read;
    layout.incomplete =
        layout.arrangement.windows.size() < root->value(QStringLiteral("windows")).toArray().size();
    QSet<QString> used;
    layout.arrangement.changePanes([&](TerminalPaneSpec& pane) {
        if (textPath(pane.savedText).isEmpty() || used.contains(pane.savedText))
            pane.savedText.clear();
        else
            used.insert(pane.savedText);
    });
    return layout;
}

QByteArray ResumeFiles::layoutContent(const TerminalArrangement& arrangement) {
    QJsonObject root = arrangement.toJson();
    root.insert(QStringLiteral("version"), formatVersion);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool ResumeFiles::hasLayout() const { return QFile::exists(path(QLatin1StringView(layoutName))); }

bool ResumeFiles::hasText(const QString& id) const {
    const QString file = textPath(id);
    return !file.isEmpty() && QFile::exists(file);
}

bool ResumeFiles::writeLayout(const QByteArray& content) {
    return content.size() <= maximumLayoutBytes &&
           write(path(QLatin1StringView(layoutName)), content);
}

ResumeFiles::Result ResumeFiles::readText(const QString& id, TerminalText& text) const {
    const QString file = textPath(id);
    if (file.isEmpty())
        return Result::Missing;
    const auto root = readObject(file, maximumTextBytes + envelopeBytes);
    if (!root)
        return Result::Missing;
    const QJsonValue lines = root->value(QStringLiteral("lines"));
    if (root->value(QStringLiteral("version")).toDouble() != formatVersion || !lines.isArray())
        return Result::Damaged;
    text.lines.clear();
    for (const QJsonValue& line : lines.toArray())
        text.lines.append(line.toString());
    text.marks = root->value(QStringLiteral("marks")).toArray();
    return Result::Read;
}

bool ResumeFiles::writeText(const QString& id, const TerminalText& text) {
    const QString file = textPath(id);
    const QJsonObject root{{QStringLiteral("version"), formatVersion},
                           {QStringLiteral("lines"), QJsonArray::fromStringList(text.lines)},
                           {QStringLiteral("marks"), text.marks}};
    const QByteArray content = QJsonDocument(root).toJson(QJsonDocument::Compact);
    return !file.isEmpty() && content.size() <= maximumTextBytes + envelopeBytes &&
           write(file, content);
}

bool ResumeFiles::removeText(const QString& id) {
    const QString file = textPath(id);
    return file.isEmpty() || !QFile::exists(file) || QFile::remove(file);
}

bool ResumeFiles::removeOthers(const QSet<QString>& ids) {
    QSet<QString> kept{QString::fromLatin1(layoutName), QString::fromLatin1(restoringName)};
    for (const QString& id : ids)
        kept.insert(id + QStringLiteral(".json"));
    bool removed = true;
    const QDir folder(directory_);
    for (const QString& name :
         folder.entryList(QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot))
        if (!kept.contains(name))
            removed = QFile::remove(folder.filePath(name)) && removed;
    return removed;
}

bool ResumeFiles::removeAll() {
    return !QFileInfo::exists(directory_) || QDir(directory_).removeRecursively();
}

void ResumeFiles::beginRestoring() {
    static_cast<void>(write(path(QLatin1StringView(restoringName)), QByteArrayLiteral("1")));
}

void ResumeFiles::endRestoring() { QFile::remove(path(QLatin1StringView(restoringName))); }

bool ResumeFiles::restoringWasCutShort() const {
    return QFile::exists(path(QLatin1StringView(restoringName)));
}

QString ResumeFiles::path(const QString& name) const { return QDir(directory_).filePath(name); }

QString ResumeFiles::textPath(const QString& id) const {
    const QUuid uuid = QUuid::fromString(id);
    return uuid.isNull() || uuid.toString(QUuid::WithoutBraces) != id
               ? QString()
               : path(id + QStringLiteral(".json"));
}

bool ResumeFiles::prepareDirectory() const {
    const QFileInfo folder(directory_);
    if (!folder.exists()) {
        if (!QDir().mkpath(folder.absolutePath()) || !QDir().mkdir(directory_, privateFolder))
            return false;
        leaveOutOfBackups(directory_);
    }
    return (QFile::permissions(directory_) & forOthers) == 0 ||
           QFile::setPermissions(directory_, privateFolder);
}

bool ResumeFiles::write(const QString& path, const QByteArray& content) const {
    if (!prepareDirectory())
        return false;
    // QSaveFile writes a file beside this one first. That file is private before it has any text,
    // and takes the place of the old one only when it is complete.
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.setPermissions(privateFile) &&
           file.write(content) == content.size() && file.commit();
}

} // namespace faifocode
