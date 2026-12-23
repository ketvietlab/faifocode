#include "teams/TeamDialogBody.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "teams/TeamPageParts.h"

#include <QScrollArea>
#include <QTimer>

namespace faifocode {

void team_dialogs::fitBody(faifo::Dialog* dialog, QScrollArea* scroll, QWidget* form) {
    QTimer::singleShot(0, scroll, [dialog, scroll, form] {
        // Wrapped text is as tall as the width it gets: measure at the viewport's width.
        const int width = scroll->viewport()->width();
        const int content = form->hasHeightForWidth() && width > 0 ? form->heightForWidth(width)
                                                                   : form->sizeHint().height();
        // The body is exactly as tall as its content, so it shrinks when shorter content
        // replaces a taller one, up to what the window leaves beside the card's margins, its
        // header, the body's padding and its footer at this zoom; past that it scrolls.
        // Those are read from where the card placed them, as size hints lag a change.
        const faifo::Appearance& appearance = faifo::Appearance::instance();
        const faifo::DialogRecipe recipe = dialog->recipe();
        QWidget* card = dialog->card();
        int footer = 0;
        for (QWidget* child : card->findChildren<QWidget*>(Qt::FindDirectChildrenOnly))
            if (!child->isAncestorOf(scroll) && child->isVisible() &&
                child->findChild<faifo::Button*>())
                footer = child->sizeHint().height();
        const int above = scroll->mapTo(card, QPoint(0, 0)).y();
        const int room = dialog->parentWidget()->height() -
                         2 * qRound(appearance.scaled(recipe.margin)) - above -
                         qRound(appearance.scaled(recipe.bodyPadding)) - footer;
        scroll->setFixedHeight(qMax(team_page::px(120), qMin(content, room)));
    });
}

} // namespace faifocode
