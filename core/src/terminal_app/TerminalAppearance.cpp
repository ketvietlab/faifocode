#include "terminal_app/TerminalAppearance.h"

#include "ui/theme/ColorSchemeCatalog.h"
#include "ui/theme/ThemeSchemeController.h"

#include "FaifoProfile.h"

#include <QApplication>
#include <QSettings>

namespace faifocode {

void restoreTerminalAppearance() {
    const qreal savedZoom =
        QSettings().value(QLatin1StringView(terminalInterfaceZoomKey), 1.0).toDouble();
    faifo::Appearance::instance().setZoom(qBound(0.75, savedZoom, 2.0));
    const QString saved = QSettings().value(QLatin1StringView(terminalAppearanceKey)).toString();
    for (const auto& [name, mode] : terminalAppearanceModes) {
        if (saved == QLatin1StringView(name)) {
            faifo::Appearance::instance().setMode(mode);
            return;
        }
    }
}

ThemeSchemeController* terminalSchemes() {
    if (auto* existing = qApp->findChild<ThemeSchemeController*>(QStringLiteral("terminalSchemes"),
                                                                 Qt::FindDirectChildrenOnly))
        return existing;
    auto* controller = new ThemeSchemeController(
        {},
        QSettings()
            .value(QLatin1StringView(terminalAppearanceKey), QStringLiteral("system"))
            .toString(),
        qApp);
    controller->setObjectName(QStringLiteral("terminalSchemes"));
    controller->start();
    return controller;
}

ColorScheme terminalProfileScheme(const TerminalProfile& profile) {
    ColorScheme scheme = terminalSchemes()->scheme();
    if (!profile.colorSchemeId.isEmpty() && profile.colorSchemeId != scheme.id) {
        // A scheme that is gone leaves the app's in place.
        if (const auto named = ColorSchemeCatalog().load(profile.colorSchemeId); named.success)
            scheme = resolveColorScheme(named.scheme);
    }
    // The standalone app historically used the page, while embedded terminals
    // used the subtle panel. Preserve that visual for reserved built-ins only.
    if (scheme.id == u"builtin-light" || scheme.id == u"builtin-dark")
        scheme.terminal[QStringLiteral("bg")] =
            scheme.ui.value(QStringLiteral("chrome.pageBackground"));
    for (const auto& [role, color] : profile.colors.asKeyValueRange())
        scheme.terminal[role] = QColor(color);
    return scheme;
}

QString terminalProfileFontFamily(const TerminalProfile& profile) {
    return profile.fontFamily.isEmpty() ? faifo::Profile::current().monoFamily()
                                        : profile.fontFamily;
}

} // namespace faifocode
