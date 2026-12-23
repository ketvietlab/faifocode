#pragma once

#include "terminal/TerminalLaunch.h"

#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QStringList>

namespace faifocode {

enum class TerminalCursorShape { Block, Bar, Underline };
enum class TerminalStartFolder { CurrentTab, Home, Custom };
enum class TerminalExitBehavior { Close, Keep, KeepOnFailure };

// How a terminal tab looks and what it starts (#609). Tabs, and whatever saves them, refer to a
// profile by `id`, which never changes: the name and the order are the user's to edit.
struct TerminalProfile final {
    static constexpr int minimumFontSizePixels = 8;
    static constexpr int maximumFontSizePixels = 48;
    static constexpr int minimumLineHeightPixels = 12;
    static constexpr int maximumLineHeightPixels = 96;
    // History is kept in memory, about 4 KB for a line of 100 columns.
    static constexpr int maximumScrollbackLines = 50000;
    static constexpr int maximumNameLength = 80;

    QString id;
    QString name;

    QString fontFamily; // Empty: the app's monospace font.
    int fontSizePixels{14};
    int lineHeightPixels{22};
    QString colorSchemeId;         // Empty: the scheme the app shows, light or dark.
    QMap<QString, QString> colors; // #rrggbb over the scheme, by role: "bg", "cursor", "ansi1".
    TerminalCursorShape cursorShape{TerminalCursorShape::Block};
    bool cursorBlink{true};
    int scrollbackLines{5000};
    bool restoreScrollback{true}; // Resume (#613) saves the text of its tabs and shows it again.

    TerminalLaunch launch;
    TerminalStartFolder startFolder{TerminalStartFolder::CurrentTab};
    QString customFolder; // May start with ~.
    TerminalExitBehavior exitBehavior{TerminalExitBehavior::Keep};

    // The roles `colors` may name: the terminal colors of a scheme.
    [[nodiscard]] static const QStringList& colorRoles();
    // Whether `entry` is NAME=value with a name a shell accepts.
    [[nodiscard]] static bool isEnvironmentEntry(const QString& entry);

    // Reads each field on its own: one that is missing, of the wrong type or unknown takes its
    // default, so a damaged profile still opens a terminal.
    [[nodiscard]] static TerminalProfile fromJson(const QJsonObject& json);
    [[nodiscard]] QJsonObject toJson() const;
    // Bounds every number and drops colors and environment entries that cannot be used.
    [[nodiscard]] TerminalProfile normalized() const;

    // `customFolder` as an absolute path, or empty when no such folder exists.
    [[nodiscard]] QString customFolderPath() const;
    // The folder a new tab starts in. A custom folder that no longer exists gives the home folder.
    [[nodiscard]] QString directoryFor(const QString& currentTabDirectory) const;
    // Whether a tab whose shell ended with `exitCode` closes.
    [[nodiscard]] bool closesAfterExit(int exitCode) const;

    bool operator==(const TerminalProfile&) const = default;
};

} // namespace faifocode
