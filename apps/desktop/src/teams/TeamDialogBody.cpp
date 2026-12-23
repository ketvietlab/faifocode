#include "teams/TeamDialogBody.h"

#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "teams/TeamPageParts.h"

#include <QEvent>
#include <QLayout>
#include <QPointer>
#include <QScrollArea>

namespace faifocode {
namespace {

// Lets every layout under `root` take in what changed, the innermost first.
void settle(QWidget* root) {
    const QList<QWidget*> inside = root->findChildren<QWidget*>();
    for (auto it = inside.crbegin(); it != inside.crend(); ++it)
        if ((*it)->layout())
            (*it)->layout()->activate();
    if (root->layout())
        root->layout()->activate();
}

class BodyFit final : public QObject {
  public:
    BodyFit(faifo::Dialog* dialog, QScrollArea* scroll, QWidget* form)
        : QObject(form), dialog_(dialog), scroll_(scroll), form_(form) {
        form->installEventFilter(this);
        scroll->viewport()->installEventFilter(this);
        dialog->parentWidget()->installEventFilter(this);
        connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
                &BodyFit::fit, Qt::QueuedConnection);
        fit();
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == (watched == form_ ? QEvent::LayoutRequest : QEvent::Resize))
            fit();
        return false;
    }

  private:
    void fit() {
        if (!dialog_ || !scroll_)
            return;
        if (fitting_) {
            again_ = true;
            return;
        }
        fitting_ = true;
        again_ = false;
        team_dialogs::fitBody(dialog_, scroll_, form_);
        // What changed meanwhile is fitted after it. Fitting what already fits changes nothing,
        // so this ends by itself; the limit is for a layout that never settles.
        QMetaObject::invokeMethod(
            this,
            [this] {
                fitting_ = false;
                rounds_ = again_ ? rounds_ + 1 : 0;
                if (again_ && rounds_ < kMostRounds)
                    fit();
            },
            Qt::QueuedConnection);
    }

    static constexpr int kMostRounds = 5;

    QPointer<faifo::Dialog> dialog_;
    QPointer<QScrollArea> scroll_;
    QWidget* form_;
    bool fitting_{false};
    bool again_{false};
    int rounds_{0};
};

} // namespace

void team_dialogs::fitBody(faifo::Dialog* dialog, QScrollArea* scroll, QWidget* form) {
    // Queued as an event, which comes before the next paint, unlike a timer.
    const auto fit = [dialog, scroll, form] {
        settle(form);
        // Wrapped text is as tall as the width it gets: measure at the width it has when
        // nothing scrolls. When it does, the height is the room there is, not the content's.
        const int width = scroll->contentsRect().width();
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
        // What stays under the scrolled part, such as why a save failed.
        int below = 0;
        const QWidget* held = scroll->parentWidget();
        if (const QLayout* column = held != card ? held->layout() : nullptr)
            for (int index = column->indexOf(scroll) + 1; index < column->count(); ++index) {
                const QLayoutItem* item = column->itemAt(index);
                if (!item->isEmpty())
                    below += column->spacing() + (item->hasHeightForWidth()
                                                      ? item->heightForWidth(held->width())
                                                      : item->sizeHint().height());
            }
        const int above = scroll->mapTo(card, QPoint(0, 0)).y();
        const int room = dialog->parentWidget()->height() -
                         2 * qRound(appearance.scaled(recipe.margin)) - above -
                         qRound(appearance.scaled(recipe.bodyPadding)) - footer - below;
        const int height = qMax(team_page::px(120), qMin(content, room));
        // Not left to the scroll area: a bar that is there narrows the text, which then takes
        // more lines and keeps the bar, although without it everything has room.
        scroll->setVerticalScrollBarPolicy(content > height ? Qt::ScrollBarAlwaysOn
                                                            : Qt::ScrollBarAlwaysOff);
        scroll->setFixedHeight(height);
        // Each layout above would pass the new height on in an event of its own, with the
        // card cutting the body or the parts of the body over each other in between.
        for (QWidget* around = scroll->parentWidget(); around; around = around->parentWidget()) {
            if (around->layout())
                around->layout()->activate();
            if (around == card)
                break;
        }
        // As tall as its content, which places the card at once.
        dialog->setCardHeight(0);
    };
    // The first time is now, so an opening dialog is not painted before it fits.
    if (dialog->isVisible() && scroll->minimumHeight() != scroll->maximumHeight())
        fit();
    QMetaObject::invokeMethod(scroll, fit, Qt::QueuedConnection);
}

faifo::Banner* team_dialogs::banner(const faifo::BannerTone tone, const QString& title,
                                    const QString& message, QWidget* parent) {
    auto* banner = new faifo::Banner(tone, title, {}, parent);
    // Given now, not above: the constructor shows a message before it sets its font, and the
    // app's stylesheet then goes back to the font from before when the form gets its dialog.
    banner->setMessage(message);
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    policy.setHeightForWidth(true);
    banner->setSizePolicy(policy);
    return banner;
}

void team_dialogs::keepFitted(faifo::Dialog* dialog, QScrollArea* scroll, QWidget* form) {
    new BodyFit(dialog, scroll, form);
}

} // namespace faifocode
