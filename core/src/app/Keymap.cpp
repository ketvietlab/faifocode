#include "app/Keymap.h"

#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QSet>
#include <QSettings>

namespace faifocode::keymap {
namespace {

const QString presetSettingsKey = QStringLiteral("keymap/preset");

// Qt's "Ctrl" is Command on macOS and "Meta" is Control, so most entries read the same on
// every platform; `mac` is for the keys a macOS keymap places elsewhere.
struct Binding final {
    const char* path;
    const char* other;
    const char* mac;
};

QList<QKeySequence> sequences(const char* keys) {
    QList<QKeySequence> result;
    if (keys == nullptr)
        return result;
    for (const QString& key : QString::fromLatin1(keys).split(QLatin1Char('|'), Qt::SkipEmptyParts))
        result.append(QKeySequence(key, QKeySequence::PortableText));
    return result;
}

// Keys VS Code places differently from FaifoCode's menus.
constexpr Binding vsCode[] = {
    {"Go/Go to Line", "Ctrl+G", "Meta+G"},
    {"Go/Go to Symbol", "Ctrl+Shift+O", "Ctrl+Shift+O"},
    // VS Code duplicates with Copy Line Down.
    {"Edit/Line/Duplicate Line", "", ""},
    {"Edit/Line/Join Lines", "", "Meta+J"},
};

constexpr Binding sublime[] = {
    {"Edit/Line/Move Line Up", "Ctrl+Shift+Up", "Ctrl+Meta+Up"},
    {"Edit/Line/Move Line Down", "Ctrl+Shift+Down", "Ctrl+Meta+Down"},
    {"Edit/Line/Copy Line Up", "", ""},
    {"Edit/Line/Copy Line Down", "", ""},
    {"Edit/Toggle Block Comment", "Ctrl+Shift+/", "Ctrl+Alt+/"},
    {"Edit/Selection/Select All Occurrences", "Alt+F3", "Ctrl+Meta+G"},
    {"Edit/Selection/Add Cursor Above", "Ctrl+Alt+Up", "Meta+Shift+Up"},
    {"Edit/Selection/Add Cursor Below", "Ctrl+Alt+Down", "Meta+Shift+Down"},
    {"Edit/Selection/Split Selection into Lines", "Ctrl+Shift+L", "Ctrl+Shift+L"},
    {"Go/Go to Symbol", "Ctrl+R", "Ctrl+R"},
    {"Go/Go to Line", "Ctrl+G", "Meta+G"},
    {"Go/Back", "Alt+-", "Meta+-"},
    {"Go/Forward", "Alt+Shift+-", "Meta+Shift+-"},
    {"View/Explorer", "Ctrl+K, Ctrl+B", "Ctrl+K, Ctrl+B"},
};

// IntelliJ IDEA's default keymap, and its macOS keymap.
constexpr Binding jetBrains[] = {
    {"Edit/Redo", "Ctrl+Shift+Z", "Ctrl+Shift+Z"},
    {"Edit/Replace", "Ctrl+R", "Ctrl+R"},
    {"Edit/Line/Duplicate Line", "Ctrl+D", "Ctrl+D"},
    {"Edit/Line/Delete Line", "Ctrl+Y", "Ctrl+Backspace"},
    {"Edit/Line/Move Line Up", "Alt+Shift+Up", "Alt+Shift+Up"},
    {"Edit/Line/Move Line Down", "Alt+Shift+Down", "Alt+Shift+Down"},
    {"Edit/Line/Copy Line Up", "", ""},
    {"Edit/Line/Copy Line Down", "", ""},
    {"Edit/Line/Join Lines", "Ctrl+Shift+J", "Meta+Shift+J"},
    {"Edit/Line/Insert Line Below", "Shift+Return", "Shift+Return"},
    {"Edit/Line/Insert Line Above", "Ctrl+Alt+Return", "Ctrl+Alt+Return"},
    // Indenting is Tab and Shift+Tab there; the macOS keys go to Back and Forward.
    {"Edit/Line/Indent Line", "", ""},
    {"Edit/Line/Outdent Line", "", ""},
    {"Edit/Toggle Block Comment", "Ctrl+Shift+/", "Ctrl+Alt+/"},
    {"Edit/Convert Case/UPPERCASE", "Ctrl+Shift+U", "Ctrl+Shift+U"},
    {"Edit/Selection/Add Next Occurrence", "Alt+J", "Meta+G"},
    {"Edit/Selection/Select All Occurrences", "Ctrl+Alt+Shift+J", "Ctrl+Meta+G"},
    {"Edit/Selection/Split Selection into Lines", "Alt+Shift+G", "Alt+Shift+G"},
    {"Go/Command Palette", "Ctrl+Shift+A", "Ctrl+Shift+A"},
    {"Go/Go to File", "Ctrl+Shift+N", "Ctrl+Shift+O"},
    {"Go/Go to Symbol", "Ctrl+F12", "Ctrl+F12"},
    {"Go/Go to Definition", "Ctrl+B", "Ctrl+B"},
    {"Go/Go to Line", "Ctrl+G", "Ctrl+L"},
    {"Go/Back", "Ctrl+Alt+Left", "Ctrl+["},
    {"Go/Forward", "Ctrl+Alt+Right", "Ctrl+]"},
    {"File/Close Tab", "Ctrl+F4", "Ctrl+W"},
    {"File/Save All", "", "Ctrl+Alt+S"},
    {"Edit/Settings", "Ctrl+Alt+S", "Ctrl+,"},
    {"Git/Source Control", "Alt+9", "Ctrl+9"},
    {"View/Explorer", "Alt+1", "Ctrl+1"},
    {"View/Terminal", "Alt+F12", "Alt+F12"},
    {"View/Next Tab", "Alt+Right", "Meta+Right"},
    {"View/Previous Tab", "Alt+Left", "Meta+Left"},
};

template <std::size_t size>
QHash<QString, QList<QKeySequence>> table(const Binding (&bindings)[size]) {
    QHash<QString, QList<QKeySequence>> result;
    for (const auto& binding : bindings) {
#ifdef Q_OS_MACOS
        const char* keys = binding.mac;
#else
        const char* keys = binding.other;
#endif
        result.insert(QString::fromLatin1(binding.path), sequences(keys));
    }
    return result;
}

void collect(const QMenu* menu, QStringList path, QList<QPair<QString, QAction*>>& commands) {
    path.append(actionPath({}, menu->title()));
    for (QAction* action : menu->actions()) {
        if (action->isSeparator())
            continue;
        if (action->menu() != nullptr) {
            collect(action->menu(), path, commands);
            continue;
        }
        commands.append({actionPath(path, action->text()), action});
    }
}

} // namespace

QString presetName(const Preset preset) {
    switch (preset) {
    case Preset::FaifoCode:
        return QStringLiteral("FaifoCode");
    case Preset::VsCode:
        return QStringLiteral("VS Code");
    case Preset::Sublime:
        return QStringLiteral("Sublime Text");
    case Preset::JetBrains:
        return QStringLiteral("JetBrains");
    }
    return {};
}

QString presetKey(const Preset preset) {
    switch (preset) {
    case Preset::FaifoCode:
        return QStringLiteral("faifocode");
    case Preset::VsCode:
        return QStringLiteral("vscode");
    case Preset::Sublime:
        return QStringLiteral("sublime");
    case Preset::JetBrains:
        return QStringLiteral("jetbrains");
    }
    return {};
}

std::optional<Preset> presetFromKey(const QString& key) {
    for (const Preset preset : presets) {
        if (presetKey(preset) == key)
            return preset;
    }
    return std::nullopt;
}

Preset loadPreset() {
    return presetFromKey(QSettings().value(presetSettingsKey).toString())
        .value_or(Preset::FaifoCode);
}

void savePreset(const Preset preset) { QSettings().setValue(presetSettingsKey, presetKey(preset)); }

QString actionPath(const QStringList& menus, const QString& text) {
    QString name = text;
    name.remove(QLatin1Char('&'));
    name.remove(QChar(0x2026)); // …
    if (name.endsWith(QStringLiteral("...")))
        name.chop(3);
    name = name.trimmed();
    return menus.isEmpty() ? name : menus.join(QLatin1Char('/')) + QLatin1Char('/') + name;
}

QHash<QString, QList<QKeySequence>> overrides(const Preset preset) {
    switch (preset) {
    case Preset::FaifoCode:
        return {};
    case Preset::VsCode:
        return table(vsCode);
    case Preset::Sublime:
        return table(sublime);
    case Preset::JetBrains:
        return table(jetBrains);
    }
    return {};
}

void Keymap::captureDefaults(const QMenuBar* menuBar) {
    commands_.clear();
    QList<QPair<QString, QAction*>> commands;
    for (QAction* top : menuBar->actions()) {
        if (top->menu() != nullptr)
            collect(top->menu(), {}, commands);
    }
    for (const auto& [path, action] : commands) {
        // The first command of a path wins; menus rebuilt at run time hold no shortcuts.
        if (!commands_.contains(path))
            commands_.insert(path, {action, action->shortcuts()});
    }
}

void Keymap::apply(const Preset preset) {
    const auto given = overrides(preset);
    QSet<QKeySequence> taken;
    for (const auto& keys : given) {
        for (const auto& key : keys)
            taken.insert(key);
    }
    for (auto command = commands_.cbegin(); command != commands_.cend(); ++command) {
        if (command->action.isNull())
            continue;
        QList<QKeySequence> keys;
        if (const auto found = given.constFind(command.key()); found != given.cend()) {
            keys = *found;
        } else {
            for (const auto& key : command->defaults) {
                if (!taken.contains(key))
                    keys.append(key);
            }
        }
        command->action->setShortcuts(keys);
    }
}

QStringList Keymap::unknownPaths(const Preset preset) const {
    QStringList unknown;
    for (const auto& path : overrides(preset).keys()) {
        if (!commands_.contains(path))
            unknown.append(path);
    }
    unknown.sort();
    return unknown;
}

} // namespace faifocode::keymap
