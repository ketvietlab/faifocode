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
        return {wide, heightAt(wide)};
    }
    // A short notice can be lower than the least height for scrolling.
    [[nodiscard]] QSize minimumSizeHint() const override {
        return {280, qMin(64, sizeHint().height())};
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::LayoutRequest)
            updateGeometry();
        const bool handled = QScrollArea::eventFilter(watched, event);
        // The content can grow while it is laid out, which only its new size tells.
        if (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Resize)
            fit();
        return handled;
    }
    void resizeEvent(QResizeEvent* event) override {
        QScrollArea::resizeEvent(event);
        if (event->oldSize().width() != event->size().width())
            updateGeometry();
        fit();
    }

  private:
    [[nodiscard]] int heightAt(const int wide) const {
        const QLayout* layout = widget()->layout();
        return layout->hasHeightForWidth() ? layout->heightForWidth(wide)
                                           : layout->sizeHint().height();
    }
    // A scroll bar narrows the form, which wraps its text into more lines and so keeps the bar
    // although everything fits without it. Whether it is needed is asked for the full width.
    void fit() {
        const QSize room = maximumViewportSize();
        const auto wanted = heightAt(room.width()) <= room.height() ? Qt::ScrollBarAlwaysOff
                                                                    : Qt::ScrollBarAsNeeded;
        if (verticalScrollBarPolicy() != wanted)
            setVerticalScrollBarPolicy(wanted);
    }
};
} // namespace faifocode
