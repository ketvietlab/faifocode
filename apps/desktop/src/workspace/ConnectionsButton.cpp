#include "workspace/ConnectionsButton.h"

#include "FaifoAppearance.h"
#include "FaifoIcons.h"
#include "FaifoRecipes.h"
#include "workspace/SidebarChrome.h"

#include <QKeyEvent>

namespace faifocode {

ConnectionsButton::ConnectionsButton(QWidget* parent)
    : faifo::Button({}, faifo::ButtonVariant::Ghost, parent) {
    setIcon(faifo::Icons::icon(faifo::Icons::codeForLucide(u"monitor")));
    setCheckable(true);
    setFocusPolicy(Qt::TabFocus);
    setAccessibleName(tr("Connections"));
    setToolTip(tr("Connections"));
}

faifo::ButtonRecipe ConnectionsButton::recipe() const {
    auto recipe = faifo::iconButtonRecipe(faifo::ControlSize::Medium, interactionState(),
                                          faifo::Appearance::instance().theme());
    if (isChecked())
        sidebar_chrome::light(recipe);
    return recipe;
}

QSize ConnectionsButton::sizeHint() const {
    const int side = qRound(faifo::Appearance::instance().scaled(recipe().height));
    return {side, side};
}

// A button answers Space by itself; Enter only inside a dialog.
void ConnectionsButton::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (!event->isAutoRepeat())
            click();
        event->accept();
        return;
    }
    faifo::Button::keyPressEvent(event);
}

} // namespace faifocode
