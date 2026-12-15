// The sidebar's colours, fonts and icons: from faifo::Tokens at the theme faifo::Appearance
// shows, and the interface zoom the window applies (#402).
#include "FaifoAppearance.h"
#include "FaifoAvatar.h"
#include "ui/ChromeGeometry.h"
#include "ui/InterfaceZoom.h"
#include "ui/SymbolIcon.h"
#include "ui/TypeScale.h"
#include "workspace/ActivityBar.h"
#include "workspace/SidebarChrome.h"
#include <QAbstractButton>
#include <QAction>
#include <QComboBox>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>

namespace faifocode {
namespace {

void setTextColor(QWidget* widget, const QStringView token) {
    QPalette palette = widget->palette();
    palette.setColor(QPalette::WindowText, sidebar_chrome::color(token));
    widget->setPalette(palette);
}

} // namespace

void ActivityBar::applyZoom(const int zoomPercent) {
    zoomPercent_ = zoomPercent;
    refreshAppearance();
    chrome_geometry::apply(this, zoomPercent);
    // Interface zoom rescales the width without a drag.
    refreshWidth();
    repositoryList_->applyZoom(zoomPercent);
}

void ActivityBar::refreshAppearance() {
    const int zoom = zoomPercent_;
    const auto font = [this, zoom](const TypeStep step, const QFont::Weight weight) {
        QFont font = this->font();
        font.setPixelSize(TypeScale::pixels(step, zoom));
        font.setWeight(weight);
        return font;
    };
    // The picker paints its own colours; its gap before the chooser follows the zoom.
    machineSelect_->setProperty("zoomPercent", zoom);
    machineSelect_->setFont(font(TypeStep::Caption, QFont::DemiBold));
    identityName_->setFont(font(TypeStep::Caption, QFont::Medium));
    setTextColor(identityName_, u"text-main");
    identitySubtitle_->setFont(font(TypeStep::Micro, QFont::Normal));
    setTextColor(identitySubtitle_, u"text-muted");
    const auto px = [zoom](const int n) { return InterfaceZoomMetrics::geometry(n, zoom); };
    identityAvatar_->setGeometry(px(7), px(11), px(29), px(29));
    if (auto* scroll = findChild<QScrollArea*>(QStringLiteral("productSidebarContext"))) {
        auto* bar = scroll->verticalScrollBar();
        bar->setStyleSheet(
            sidebar_chrome::scrollBarSheet(zoom, bar->property("scrolling").toBool()));
    }
    refreshIcons();
}

void ActivityBar::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), sidebar_chrome::color(u"sidebar-bg"));
    painter.fillRect(QRect(width() - 1, 0, 1, height()), sidebar_chrome::color(u"panel-border"));
}

void ActivityBar::refreshIcons() {
    const auto colorFor = [](const QString& role) {
        if (role == QStringLiteral("accent"))
            return sidebar_chrome::color(u"accent-text");
        if (role == QStringLiteral("main"))
            return sidebar_chrome::color(u"text-main");
        if (role == QStringLiteral("positive"))
            return sidebar_chrome::color(u"positive");
        if (role == QStringLiteral("warning"))
            return sidebar_chrome::color(u"warning");
        if (role == QStringLiteral("danger"))
            return sidebar_chrome::color(u"danger");
        return sidebar_chrome::color(u"text-muted");
    };
    for (auto* label : findChildren<QLabel*>()) {
        const auto body = label->property("symbolName").toByteArray();
        if (body.isEmpty())
            continue;
        label->setPixmap(symbol_icon::pixmap(
            body, colorFor(label->property("symbolColorRole").toString()), label->size()));
    }
    // Icons render at the size they are shown so the stroke keeps its on-screen width.
    for (auto* action : userMenu_->actions()) {
        const auto body = action->property("symbolName").toByteArray();
        if (!body.isEmpty())
            action->setIcon(QIcon(symbol_icon::pixmap(body, colorFor({}), QSize(16, 16))));
    }
}

ActivityBar::Mode ActivityBar::mode() const noexcept { return mode_; }

} // namespace faifocode
