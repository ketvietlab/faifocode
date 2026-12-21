#pragma once

#include <QEvent>
#include <QLayout>
#include <QResizeEvent>
#include <QScrollArea>
#include <QWidget>

namespace faifocode {
// Its height comes from its width: the minimum a wrapped label reports is for a much narrower
// one, and would leave a scroll area with nothing to scroll to.
class WorktreeSetupForm final : public QWidget {
  public:
    [[nodiscard]] QSize minimumSizeHint() const override {
        return {QWidget::minimumSizeHint().width(), 0};
    }
};

// A scroll area as tall as its content until the window runs out of room.
class WorktreeSetupScroll final : public QScrollArea {
  public:
    explicit WorktreeSetupScroll(QWidget* form) {
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setFocusPolicy(Qt::NoFocus);
        viewport()->setAutoFillBackground(false);
        setWidget(form);
        form->setAutoFillBackground(false);
        form->installEventFilter(this);
    }
    [[nodiscard]] QSize sizeHint() const override {
        const int wide = qMax(width(), 320);
        const QLayout* layout = widget()->layout();
        const int tall = layout->hasHeightForWidth() ? layout->heightForWidth(wide)
                                                     : layout->sizeHint().height();
        return {wide, tall};
    }
    [[nodiscard]] QSize minimumSizeHint() const override { return {280, 120}; }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::LayoutRequest)
            updateGeometry();
        return QScrollArea::eventFilter(watched, event);
    }
    void resizeEvent(QResizeEvent* event) override {
        QScrollArea::resizeEvent(event);
        if (event->oldSize().width() != event->size().width())
            updateGeometry();
    }
};
} // namespace faifocode
