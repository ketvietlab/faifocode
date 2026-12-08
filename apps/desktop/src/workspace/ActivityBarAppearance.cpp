#include "ui/ChromeGeometry.h"
#include "ui/SymbolIcon.h"
#include "ui/Theme.h"
#include "ui/TypeScale.h"
#include "workspace/ActivityBar.h"
#include <QLabel>
#include <QToolButton>
namespace faifocode {
void ActivityBar::applyPalette(const ThemePalette& palette, const int zoomPercent) {
    if (auto* avatar = findChild<QLabel*>(QStringLiteral("productIdentityAvatar"))) {
        const auto px = [zoomPercent](int n) {
            return InterfaceZoomMetrics::geometry(n, zoomPercent);
        };
        avatar->setGeometry(px(7), px(11), px(29), px(29));
    }
    const QString controlBorder = palette.border;
    const QString sidebarAccent = palette.accentText;
    const QString sheet = TypeScale::apply(QStringLiteral(R"(
        QWidget#activityBar { border-right: 1px solid %1; background: %2; }
        QScrollArea#productSidebarContext, QScrollArea#productSidebarContext > QWidget > QWidget,
        QWidget#productSidebarContextBody { border: 0; background: transparent; }
        QScrollBar:vertical { width: 5px; border: 0; background: transparent; }
        QScrollBar::handle:vertical { min-height: 24px; border-radius: 2px; background: %9; }
        QScrollBar[scrolling="false"]::handle:vertical { background: transparent; }
        QScrollBar[scrolling="false"]:hover::handle:vertical { background: %9; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QFrame#productSidebarRule { border: 0; background: %1; }
        QToolButton { text-align: left; }
        QToolButton[kvRole="productSearch"] { min-height: 30px; max-height: 30px; padding: 0 8px; border: 1px solid %10; border-radius: 5px; background: %4; color: %5; font-size: {{caption}}px; }
        QToolButton[kvRole="productSearch"]:hover { border-color: %12; }
        QLabel[kvRole="productSidebarSection"] { color: %5; font-size: {{caption}}px; font-weight: 500; }
        QToolButton[kvRole="productSectionAction"] { padding: 0; border: 0; border-radius: 4px; background: transparent; }
        QToolButton[kvRole="productSectionAction"]:hover { background: %7; }
        QComboBox#productMachineSelect { min-height:28px; padding:0 18px 0 0; border:0; background:transparent; color:%6; font-size:{{caption}}px; font-weight:600; }
        QComboBox#productMachineSelect:hover { color:%3; }
        QComboBox#productMachineSelect:focus { outline:1px solid %11; }
        QComboBox#productMachineSelect::drop-down { width:17px; border:0; background:transparent; }
        QComboBox#productMachineSelect QAbstractItemView { background:%4; color:%3; border:1px solid %10; selection-background-color:%8; }
        QPushButton[kvRole="productShowMoreConversations"] { text-align: left; padding: 0; border: 0; background: transparent; color: %6; font-size: {{px:12}}px; font-weight: 500; }
        QPushButton[kvRole="productShowMoreConversations"]:hover { color: %3; }
        QMenu#productUserMenu { padding: 4px; border: 1px solid %10; border-radius: 6px; background: %4; }
        QMenu#productUserMenu::item { padding: 5px 18px 5px 8px; border-radius: 4px; color: %3; font-size: {{body}}px; }
        QMenu#productUserMenu::item:selected { background: %7; }
        QToolButton[kvRole="productIdentity"] { padding: 7px 7px 7px 43px; border: 0; border-top: 1px solid %1; border-radius: 0; background: transparent; color: %6; font-size: {{caption}}px; }
        QToolButton[kvRole="productIdentity"]:hover { background: %7; }
        QToolButton[kvRole="productUpdateReady"] { margin: 0 2px 4px 2px; padding: 7px 9px; border: 1px solid %11; border-radius: 6px; background: %8; color: %11; font-size: {{caption}}px; font-weight: 550; }
        QToolButton[kvRole="productUpdateReady"]:hover { background: %7; }
        QLabel#productIdentityName { background: transparent; color: %3; font-size: {{caption}}px; font-weight: 500; }
        QLabel#productIdentitySubtitle { background: transparent; color: %5; font-size: {{micro}}px; }
        QLabel#productIdentityAvatar { border: 1px solid %10; border-radius: 14px; background: %4; color: %11; font-size: {{micro}}px; font-weight: 600; }
    )"),
                                           zoomPercent);
    setStyleSheet(sheet.arg(palette.border, palette.sidebarBackground, palette.textMain,
                            palette.panelBackground, palette.textMuted, palette.textSecondary,
                            palette.surfaceHover, palette.accentSubtle, palette.textDisabled,
                            controlBorder, sidebarAccent, palette.borderStrong));
    chrome_geometry::apply(this, zoomPercent);
    // Interface zoom rescales the width without a drag.
    refreshWidth();
    repositoryList_->applyZoom(zoomPercent);
    iconMainColor_ = palette.textMain;
    iconMutedColor_ = palette.textMuted;
    iconAccentColor_ = sidebarAccent;
    iconPositiveColor_ = palette.positive;
    iconWarningColor_ = palette.warning;
    iconDangerColor_ = palette.danger;
    refreshIcons();
}

void ActivityBar::refreshIcons() {
    for (auto* button : findChildren<QToolButton*>()) {
        const auto body = button->property("symbolName").toByteArray();
        if (body.isEmpty())
            continue;
        QString color = iconMutedColor_;
        if (button->property("symbolColorRole").toString() == QStringLiteral("main"))
            color = iconMainColor_;
        button->setIcon(QIcon(symbol_icon::pixmap(body, QColor(color), button->iconSize())));
    }
    for (auto* label : findChildren<QLabel*>()) {
        const auto body = label->property("symbolName").toByteArray();
        if (body.isEmpty())
            continue;
        const QString role = label->property("symbolColorRole").toString();
        QString color = iconMutedColor_;
        if (role == QStringLiteral("accent"))
            color = iconAccentColor_;
        else if (role == QStringLiteral("main"))
            color = iconMainColor_;
        else if (role == QStringLiteral("positive"))
            color = iconPositiveColor_;
        else if (role == QStringLiteral("warning"))
            color = iconWarningColor_;
        else if (role == QStringLiteral("danger"))
            color = iconDangerColor_;
        label->setPixmap(symbol_icon::pixmap(body, QColor(color), label->size()));
    }
}

ActivityBar::Mode ActivityBar::mode() const noexcept { return mode_; }

} // namespace faifocode
