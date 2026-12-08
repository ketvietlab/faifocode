#pragma once

#include <QHash>
#include <QKeySequence>
#include <QList>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <optional>

class QAction;
class QMenuBar;

namespace faifocode::keymap {

// The default shortcuts of another editor, laid over the menus' own. FaifoCode is the menus
// as built; the others change only the commands whose keys differ.
enum class Preset { FaifoCode, VsCode, Sublime, JetBrains };

inline constexpr Preset presets[] = {Preset::FaifoCode, Preset::VsCode, Preset::Sublime,
                                     Preset::JetBrains};

[[nodiscard]] QString presetName(Preset preset);
// The value stored in the settings.
[[nodiscard]] QString presetKey(Preset preset);
[[nodiscard]] std::optional<Preset> presetFromKey(const QString& key);
[[nodiscard]] Preset loadPreset();
void savePreset(Preset preset);

// A command's path through the menus, such as "Edit/Line/Delete Line": menu titles and the
// action's text without mnemonics or ellipses.
[[nodiscard]] QString actionPath(const QStringList& menus, const QString& text);

// The shortcuts a preset gives, by action path, for this platform. An empty list leaves the
// command without a shortcut, because the preset uses its keys for something else.
[[nodiscard]] QHash<QString, QList<QKeySequence>> overrides(Preset preset);

// Remembers every menu command's own shortcuts so a preset can be laid over them and taken
// off again.
class Keymap final {
  public:
    void captureDefaults(const QMenuBar* menuBar);
    // Gives each command the preset's shortcuts or its own. A command keeps its own only
    // when the preset does not hand those keys to another command.
    void apply(Preset preset);
    // Paths the preset names that no menu command has.
    [[nodiscard]] QStringList unknownPaths(Preset preset) const;

  private:
    struct Command final {
        QPointer<QAction> action;
        QList<QKeySequence> defaults;
    };
    QHash<QString, Command> commands_;
};

} // namespace faifocode::keymap
