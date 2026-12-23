#include "terminal/TerminalProfile.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>

#include <array>
#include <utility>

namespace faifocode {
namespace {

template <typename Value> using Names = std::array<std::pair<const char*, Value>, 3>;

constexpr Names<TerminalCursorShape> cursorNames{{{"block", TerminalCursorShape::Block},
                                                  {"bar", TerminalCursorShape::Bar},
                                                  {"underline", TerminalCursorShape::Underline}}};
constexpr Names<TerminalStartFolder> folderNames{{{"currentTab", TerminalStartFolder::CurrentTab},
                                                  {"home", TerminalStartFolder::Home},
                                                  {"custom", TerminalStartFolder::Custom}}};
constexpr Names<TerminalExitBehavior> exitNames{
    {{"close", TerminalExitBehavior::Close},
     {"keep", TerminalExitBehavior::Keep},
     {"keepOnFailure", TerminalExitBehavior::KeepOnFailure}}};

template <typename Value>
Value valueFor(const Names<Value>& names, const QJsonValue& json, const Value fallback) {
    const QString text = json.toString();
    for (const auto& [name, value] : names)
        if (text == QLatin1StringView(name))
            return value;
    return fallback;
}

template <typename Value> QString nameFor(const Names<Value>& names, const Value value) {
    for (const auto& [name, candidate] : names)
        if (candidate == value)
            return QString::fromLatin1(name);
    return QString::fromLatin1(names.front().first);
}

} // namespace

const QStringList& TerminalProfile::colorRoles() {
    static const QStringList roles = [] {
        QStringList names{QStringLiteral("fg"), QStringLiteral("bg"), QStringLiteral("cursor"),
                          QStringLiteral("selection")};
        for (int index = 0; index < 16; ++index)
            names.append(QStringLiteral("ansi%1").arg(index));
        return names;
    }();
    return roles;
}

bool TerminalProfile::isEnvironmentEntry(const QString& entry) {
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*="));
    return pattern.match(entry).hasMatch() && !entry.contains(QChar::Null);
}

TerminalProfile TerminalProfile::fromJson(const QJsonObject& json) {
    const auto value = [&json](const char* key) { return json.value(QLatin1StringView(key)); };
    TerminalProfile profile;
    profile.id = value("id").toString();
    profile.name = value("name").toString();
    profile.fontFamily = value("fontFamily").toString();
    profile.fontSizePixels = value("fontSizePixels").toInt(profile.fontSizePixels);
    profile.lineHeightPixels = value("lineHeightPixels").toInt(profile.lineHeightPixels);
    profile.colorSchemeId = value("colorScheme").toString();
    const QJsonObject colors = value("colors").toObject();
    for (auto color = colors.begin(); color != colors.end(); ++color)
        profile.colors.insert(color.key(), color.value().toString());
    profile.cursorShape = valueFor(cursorNames, value("cursorShape"), profile.cursorShape);
    profile.cursorBlink = value("cursorBlink").toBool(profile.cursorBlink);
    profile.scrollbackLines = value("scrollbackLines").toInt(profile.scrollbackLines);
    profile.restoreScrollback = value("restoreScrollback").toBool(profile.restoreScrollback);
    profile.launch.command = value("command").toString();
    for (const QJsonValue& entry : value("environment").toArray())
        profile.launch.environment.append(entry.toString());
    profile.startFolder = valueFor(folderNames, value("startFolder"), profile.startFolder);
    profile.customFolder = value("customFolder").toString();
    profile.exitBehavior = valueFor(exitNames, value("onExit"), profile.exitBehavior);
    return profile.normalized();
}

QJsonObject TerminalProfile::toJson() const {
    QJsonObject colorValues;
    for (const auto& [role, color] : colors.asKeyValueRange())
        colorValues.insert(role, color);
    return {
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), name},
        {QStringLiteral("fontFamily"), fontFamily},
        {QStringLiteral("fontSizePixels"), fontSizePixels},
        {QStringLiteral("lineHeightPixels"), lineHeightPixels},
        {QStringLiteral("colorScheme"), colorSchemeId},
        {QStringLiteral("colors"), colorValues},
        {QStringLiteral("cursorShape"), nameFor(cursorNames, cursorShape)},
        {QStringLiteral("cursorBlink"), cursorBlink},
        {QStringLiteral("scrollbackLines"), scrollbackLines},
        {QStringLiteral("restoreScrollback"), restoreScrollback},
        {QStringLiteral("command"), launch.command},
        {QStringLiteral("environment"), QJsonArray::fromStringList(launch.environment)},
        {QStringLiteral("startFolder"), nameFor(folderNames, startFolder)},
        {QStringLiteral("customFolder"), customFolder},
        {QStringLiteral("onExit"), nameFor(exitNames, exitBehavior)},
    };
}

TerminalProfile TerminalProfile::normalized() const {
    TerminalProfile profile = *this;
    profile.name = name.simplified().left(maximumNameLength);
    if (profile.name.isEmpty())
        profile.name = QStringLiteral("Profile");
    profile.fontFamily = fontFamily.trimmed();
    profile.fontSizePixels = qBound(minimumFontSizePixels, fontSizePixels, maximumFontSizePixels);
    profile.lineHeightPixels = qBound(qMax(minimumLineHeightPixels, profile.fontSizePixels),
                                      lineHeightPixels, maximumLineHeightPixels);
    static const QRegularExpression color(QStringLiteral("^#[0-9A-Fa-f]{6}$"));
    profile.colors.removeIf([](const auto entry) {
        return !colorRoles().contains(entry.key()) || !color.match(entry.value()).hasMatch();
    });
    profile.scrollbackLines = qBound(0, scrollbackLines, maximumScrollbackLines);
    profile.launch.command = launch.command.trimmed();
    profile.launch.command.remove(QChar::Null);
    profile.launch.environment.removeIf(
        [](const QString& entry) { return !isEnvironmentEntry(entry); });
    profile.customFolder = customFolder.trimmed();
    return profile;
}

QString TerminalProfile::customFolderPath() const {
    QString path = customFolder;
    if (path == QStringLiteral("~") || path.startsWith(QStringLiteral("~/")))
        path.replace(0, 1, QDir::homePath());
    return QDir::isAbsolutePath(path) && QFileInfo(path).isDir() ? QDir::cleanPath(path)
                                                                 : QString();
}

QString TerminalProfile::directoryFor(const QString& currentTabDirectory) const {
    const QString path = startFolder == TerminalStartFolder::CurrentTab ? currentTabDirectory
                         : startFolder == TerminalStartFolder::Custom   ? customFolderPath()
                                                                        : QString();
    return path.isEmpty() ? QDir::homePath() : path;
}

bool TerminalProfile::closesAfterExit(const int exitCode) const {
    return exitBehavior == TerminalExitBehavior::Close ||
           (exitBehavior == TerminalExitBehavior::KeepOnFailure && exitCode == 0);
}

} // namespace faifocode
