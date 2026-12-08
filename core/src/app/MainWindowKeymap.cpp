#include "app/MainWindow.h"

#include <QAction>
#include <QActionGroup>
#include <QMenu>
#include <QMenuBar>

namespace faifocode {

void MainWindow::createKeymapMenu(QMenu* parent) {
    keymapMenu_ = parent->addMenu(QStringLiteral("Keymap"));
    auto* group = new QActionGroup(keymapMenu_);
    for (const keymap::Preset preset : keymap::presets) {
        auto* action = keymapMenu_->addAction(keymap::presetName(preset));
        action->setCheckable(true);
        action->setData(keymap::presetKey(preset));
        group->addAction(action);
        connect(action, &QAction::triggered, this, [this, preset] { applyKeymap(preset); });
    }
}

void MainWindow::applyKeymap(const keymap::Preset preset) {
    keymap_.apply(preset);
    keymap::savePreset(preset);
    for (QAction* action : keymapMenu_->actions())
        action->setChecked(action->data().toString() == keymap::presetKey(preset));
}

void MainWindow::loadKeymap() {
    // Every menu is built by now, so each command's own keys are what FaifoCode gives it.
    keymap_.captureDefaults(menuBar());
    const keymap::Preset preset = keymap::loadPreset();
    keymap_.apply(preset);
    for (QAction* action : keymapMenu_->actions())
        action->setChecked(action->data().toString() == keymap::presetKey(preset));
}

} // namespace faifocode
