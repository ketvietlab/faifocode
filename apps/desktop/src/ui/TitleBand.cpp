#include "ui/TitleBand.h"

#include "ui/CaptionButtons.h"
#include "ui/MacTitleBar.h"
#include "ui/OneBandHeader.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QWindow>

namespace faifocode {
namespace {
qreal buttonsRight = 0;
bool menuLayout = false;
} // namespace

void TitleBand::setMenuLayout(const bool enabled) { menuLayout = enabled; }

bool TitleBand::movable() { return buttonsRight > 0 || menuLayout; }

void TitleBand::setWindowButtonsRight(const qreal points) { buttonsRight = qMax<qreal>(0, points); }

qreal TitleBand::windowButtonsRight() { return buttonsRight; }

int TitleBand::bandHeight(const qreal zoom) {
    // The system's own window buttons are centred in a band kHeight points tall at every zoom, so
    // the band never shrinks below them. The menu layout draws its buttons, which follow the zoom.
    const int scaled = qRound(faifo::Appearance::scale(kHeight, zoom));
    return buttonsRight > 0 && !menuLayout ? qMax(kHeight, scaled) : scaled;
}

qreal TitleBand::toggleLeft(const qreal zoom, const qreal buttonsRight) {
    return buttonsRight > 0 ? buttonsRight + faifo::Appearance::scale(10, zoom)
                            : faifo::Appearance::scale(8, zoom);
}

void TitleBand::setWindowButtonsShown(const bool shown) {
    if (shown == buttonsShown_)
        return;
    buttonsShown_ = shown;
    relayout();
    emit toggleMoved();
}

qreal TitleBand::toggleX() const {
    const qreal zoom = faifo::Appearance::instance().zoom();
    const qreal x = toggleLeft(zoom, buttonsShown_ ? buttonsRight : 0);
    if (!menuLayout)
        return x;
    return x + menu_->sizeHint().width() + qRound(faifo::Appearance::scale(2, zoom));
}

qreal TitleBand::toggleRight() const { return toggleX() + toggle_->sizeHint().width(); }

void TitleBand::setLeadingControls(const bool shown) {
    if (shown == leadingControls_)
        return;
    leadingControls_ = shown;
    relayout();
}

void TitleBand::setToggleShown(const bool shown) {
    if (shown == toggleShown_)
        return;
    toggleShown_ = shown;
    relayout();
}

void TitleBand::setTrailing(const QList<QWidget*>& widgets, const int margin, const int spacing) {
    trailing_ = widgets;
    trailingMargin_ = margin;
    trailingSpacing_ = spacing;
    for (QWidget* widget : trailing_) {
        widget->setParent(this);
        widget->show();
    }
    relayout();
}

TitleBand::TitleBand(const Surface surface, QWidget* parent)
    : QWidget(parent), surface_(surface),
      toggle_(new faifo::IconButton(faifo::Icons::icon(u"panel-left"), tr("Hide sidebar"), this)),
      menu_(new faifo::IconButton(appMenuIcon(), tr("Menu"), this)) {
    setObjectName(QStringLiteral("titleBand"));
    toggle_->setObjectName(QStringLiteral("sidebarToggle"));
    // As on macOS: a click leaves the keyboard where it was.
    toggle_->setFocusPolicy(Qt::TabFocus);
    connect(toggle_, &QAbstractButton::clicked, this, &TitleBand::sidebarToggleClicked);
    menu_->setObjectName(QStringLiteral("appMenuButton"));
    // Reached with Tab; a click leaves the keyboard where it was, so Esc returns there.
    menu_->setFocusPolicy(Qt::TabFocus);
    connect(menu_, &QAbstractButton::clicked, this, &TitleBand::menuRequested);
    auto& appearance = faifo::Appearance::instance();
    connect(&appearance, &faifo::Appearance::zoomChanged, this, [this] { relayout(); });
    connect(&appearance, &faifo::Appearance::themeChanged, this, [this] { update(); });
    relayout();
}

void TitleBand::refresh() {
    relayout();
    emit toggleMoved();
}

void TitleBand::setSidebarOpen(const bool open) {
    toggle_->setLabel(open ? tr("Hide sidebar") : tr("Show sidebar"));
    updateToggleToolTip();
}

void TitleBand::setSidebarKeys(const QString& keys) {
    sidebarKeys_ = keys;
    updateToggleToolTip();
}

void TitleBand::updateToggleToolTip() {
    const QString name = toggle_->accessibleName();
    toggle_->setToolTip(sidebarKeys_.isEmpty() ? name
                                               : QStringLiteral("%1 (%2)").arg(name, sidebarKeys_));
}

void TitleBand::relayout() {
    const qreal zoom = faifo::Appearance::instance().zoom();
    setFixedHeight(bandHeight(zoom));
    toggle_->resize(toggle_->sizeHint());
    // The toggle keeps its place in the window, wherever the band starts.
    const int origin = window() == this ? 0 : mapTo(window(), QPoint()).x();
    toggle_->move(qRound(toggleX()) - origin, (height() - toggle_->height()) / 2);
    toggle_->setVisible(leadingControls_ && toggleShown_);
    menu_->resize(menu_->sizeHint());
    menu_->move(qRound(toggleLeft(zoom, buttonsShown_ ? buttonsRight : 0)) - origin,
                (height() - menu_->height()) / 2);
    menu_->setVisible(menuLayout && leadingControls_);
    int right = width() - qRound(faifo::Appearance::scale(trailingMargin_, zoom));
    for (auto widget = trailing_.crbegin(); widget != trailing_.crend(); ++widget) {
        (*widget)->resize((*widget)->sizeHint());
        right -= (*widget)->width();
        (*widget)->move(right, (height() - (*widget)->height()) / 2);
        right -= qRound(faifo::Appearance::scale(trailingSpacing_, zoom));
    }
}

void TitleBand::paintEvent(QPaintEvent*) {
    if (surface_ != Surface::Page)
        return;
    const auto theme = faifo::Appearance::instance().theme();
    QPainter painter(this);
    painter.fillRect(rect(), faifo::Tokens::color(u"page-bg", theme));
    painter.fillRect(QRect(0, height() - 1, width(), 1),
                     faifo::Tokens::color(u"panel-border", theme));
}

void TitleBand::mousePressEvent(QMouseEvent* event) {
    pressing_ = event->button() == Qt::LeftButton && movable();
    pressed_ = event->position().toPoint();
    // A gesture the band answers stops here: passed on, a drag surface under the band (the
    // sidebar) would answer it too.
    if (!pressing_)
        QWidget::mousePressEvent(event);
}

void TitleBand::mouseMoveEvent(QMouseEvent* event) {
    // Moving starts past the drag distance, so a double-click still reaches the band.
    if (pressing_ && (event->position().toPoint() - pressed_).manhattanLength() >=
                         QApplication::startDragDistance()) {
        pressing_ = false;
        if (QWindow* handle = window()->windowHandle())
            OneBandHeader::startMove(handle);
    }
    QWidget::mouseMoveEvent(event);
}

void TitleBand::mouseReleaseEvent(QMouseEvent* event) {
    pressing_ = false;
    QWidget::mouseReleaseEvent(event);
}

void TitleBand::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !movable()) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    // Not passed on, as a press is not: the window would be maximized and restored at once.
    if (menuLayout)
        OneBandHeader::toggleMaximized(window()->windowHandle());
    else
        mac_title_bar::doubleClicked(window()->windowHandle());
}

void TitleBand::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    relayout();
}

void TitleBand::moveEvent(QMoveEvent* event) {
    QWidget::moveEvent(event);
    relayout();
}

void TitleBand::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    relayout();
}

} // namespace faifocode
