#include "teams/TeamAgentLabel.h"

#include "FaifoButton.h"
#include "teams/TeamKeyboardToolTip.h"

#include <QEvent>
#include <QFontMetrics>

#include <utility>

namespace faifocode {
namespace {

class FittedLabel final : public QObject {
  public:
    FittedLabel(faifo::Button* button, QString text, QString mark)
        : QObject(button), button_(button), mark_(std::move(mark)) {
        button->setMinimumWidth(80);
        button->setSizePolicy(QSizePolicy::Ignored, button->sizePolicy().verticalPolicy());
        button->installEventFilter(this);
        // Whole, the label has nothing to add; cut, the keyboard needs a way to the rest.
        openToolTipForKeyboard(button, [this] { return cut_; });
        setText(std::move(text));
    }

    void setText(QString text) {
        text_ = std::move(text);
        button_->setToolTip(text_);
        fit();
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == button_ &&
            (event->type() == QEvent::Resize || event->type() == QEvent::Show))
            fit();
        return false;
    }

  private:
    void fit() {
        const QFontMetrics metrics(button_->font());
        // What the button adds around its text, measured on the text it shows now.
        const int chrome = button_->sizeHint().width() - metrics.horizontalAdvance(button_->text());
        const int room = button_->width() - chrome - metrics.horizontalAdvance(mark_);
        const bool whole = !button_->isVisible() || metrics.horizontalAdvance(text_) <= room;
        cut_ = !whole;
        const QString shown =
            (whole ? text_ : metrics.elidedText(text_, Qt::ElideRight, qMax(0, room))) + mark_;
        if (shown != button_->text())
            button_->setText(shown);
    }

    faifo::Button* button_;
    QString mark_;
    QString text_;
    bool cut_{false};
};

} // namespace

void setTeamAgentLabel(faifo::Button* button, const QString& text, const QString& mark) {
    for (QObject* child : button->children()) {
        if (auto* fitted = dynamic_cast<FittedLabel*>(child)) {
            fitted->setText(text);
            return;
        }
    }
    new FittedLabel(button, text, mark);
}

} // namespace faifocode
