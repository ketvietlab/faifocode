#include "app/TabScrollButtons.h"

#include "FaifoAppearance.h"
#include "FaifoRecipes.h"
#include "app/MainWindow.h"
#include "ui/Theme.h"

#include <QTabBar>
#include <QToolButton>

namespace faifocode {
namespace {

void styleTabScrollButton(QToolButton& button) {
    const auto& appearance = faifo::Appearance::instance();
    const auto theme = appearance.theme();
    const auto rest = faifo::iconButtonRecipe(faifo::ControlSize::Small, {}, theme);
    const auto hover = faifo::iconButtonRecipe(faifo::ControlSize::Small, {.hovered = true}, theme);
    const auto pressed =
        faifo::iconButtonRecipe(faifo::ControlSize::Small, {.pressed = true}, theme);
    const auto disabled =
        faifo::iconButtonRecipe(faifo::ControlSize::Small, {.enabled = false}, theme);
    auto disabledInk = disabled.text;
    disabledInk.setAlphaF(disabledInk.alphaF() * disabled.opacity);

    // QTabBar lays out these buttons itself. The application button padding consumes
    // their content rect, so keep the Qt scrolling behavior and apply the kit recipe.
    button.setStyleSheet(
        QStringLiteral("QToolButton { min-height: 0; padding: 0; border: 0; border-radius: %1px; "
                       "background: transparent; color: %2; }"
                       "QToolButton:hover { background: %3; }"
                       "QToolButton:pressed { background: %4; }"
                       "QToolButton:disabled { background: transparent; color: %5; }")
            .arg(qRound(appearance.scaled(rest.radius)))
            .arg(rest.text.name(QColor::HexArgb), hover.background.name(QColor::HexArgb),
                 pressed.background.name(QColor::HexArgb), disabledInk.name(QColor::HexArgb)));
}

} // namespace

void installKitTabScrollButtons(QTabBar& tabBar, ThemeManager& theme) {
    const auto install = [&tabBar, &theme](const QString& name, const QString& label) {
        auto* button = tabBar.findChild<QToolButton*>(name, Qt::FindDirectChildrenOnly);
        if (button == nullptr)
            return;
        button->setToolTip(label);
        button->setAccessibleName(label);
        const auto apply = [&tabBar, button] {
            styleTabScrollButton(*button);
            // QTabBar splits its scroller width between the two buttons. The style's own
            // width gives each less than it draws, so they would overlap.
            tabBar.setStyleSheet(QStringLiteral("QTabBar::scroller { width: %1px; }")
                                     .arg(2 * button->sizeHint().width()));
        };
        apply();
        QObject::connect(&theme, &ThemeManager::themeChanged, button, apply);
    };
    install(QStringLiteral("ScrollLeftButton"), MainWindow::tr("Scroll to earlier tabs"));
    install(QStringLiteral("ScrollRightButton"), MainWindow::tr("Scroll to later tabs"));
}

} // namespace faifocode
