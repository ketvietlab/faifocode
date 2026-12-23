#include "teams/TeamAgentLabel.h"

#include "FaifoButton.h"

#include <QEvent>
#include <QFontMetrics>

#include <utility>

namespace faifocode {
namespace {

class FittedLabel final : public QObject {
  public:
    FittedLabel(faifo::Button* button, QString text) : QObject(button), button_(button) {
        button->setMinimumWidth(80);
        button->setSizePolicy(QSizePolicy::Ignored, button->sizePolicy().verticalPolicy());
        button->installEventFilter(this);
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
        const int room = button_->width() - chrome;
        const QString shown = !button_->isVisible() || metrics.horizontalAdvance(text_) <= room
                                  ? text_
                                  : metrics.elidedText(text_, Qt::ElideRight, qMax(0, room));
        if (shown != button_->text())
            button_->setText(shown);
    }

    faifo::Button* button_;
    QString text_;
};

} // namespace

void setTeamAgentLabel(faifo::Button* button, const QString& text) {
    for (QObject* child : button->children()) {
        if (auto* fitted = dynamic_cast<FittedLabel*>(child)) {
            fitted->setText(text);
            return;
        }
    }
    new FittedLabel(button, text);
}

} // namespace faifocode
