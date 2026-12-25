#pragma once

#include <QString>

#include <functional>

class QFrame;
class QWidget;

namespace faifocode {

// A command in the kit's code block, selectable, with Copy in the corner. The frame is named
// providerSetupCommand, its text providerSetupCommandText and its button providerSetupCopy;
// the owning card's style sheet colours them.
[[nodiscard]] QFrame* commandBlock(const QString& command, QWidget* parent,
                                   std::function<void()> copied);
// The colours of that block, to append to the owner's style sheet.
[[nodiscard]] QString commandBlockStyle();

} // namespace faifocode
