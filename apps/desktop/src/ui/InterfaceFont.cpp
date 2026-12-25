#include "ui/InterfaceFont.h"

#include "ui/Theme.h"
#include "ui/TypeScale.h"

#include <QApplication>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QStringList>
#include <QToolTip>

static void initializeInterfaceFontResources() {
    Q_INIT_RESOURCE(faifocode_ui_fonts);
    Q_INIT_RESOURCE(faifocode_ui_fonts_mono);
}

namespace faifocode {
namespace {

QString loadedPortoFaifoSansFamily() {
    static const QString family = [] {
        initializeInterfaceFontResources();
        for (const auto* style : {"Light", "Regular", "Medium", "SemiBold", "Bold"}) {
            const auto path =
                QStringLiteral(":/faifocode/fonts/PortoFaifoSans-%1.ttf").arg(QLatin1String(style));
            const int id = QFontDatabase::addApplicationFont(path);
            if (id < 0 ||
                !QFontDatabase::applicationFontFamilies(id).contains("Porto Faifo Sans")) {
                qWarning("Unable to register embedded Porto Faifo Sans %s", style);
                return QString{};
            }
        }
        // Porto Faifo Mono ships beside it for code and the terminal.
        for (const auto* style : {"Regular", "Medium", "Bold"}) {
            const auto path = QStringLiteral(":/faifocode/fonts/TTF/PortoFaifoMono-%1.ttf")
                                  .arg(QLatin1String(style));
            if (QFontDatabase::addApplicationFont(path) < 0)
                qWarning("Unable to register embedded Porto Faifo Mono %s", style);
        }
        return QStringLiteral("Porto Faifo Sans");
    }();
    return family;
}

} // namespace

QString InterfaceUiFont::resolvedFamily() {
    const auto portoFaifo = loadedPortoFaifoSansFamily();
    if (!portoFaifo.isEmpty())
        return portoFaifo;
    return QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
}

QString InterfaceUiFont::styleSheetFamilyList() {
    QStringList quoted;
    const auto portoFaifo = loadedPortoFaifoSansFamily();
    if (!portoFaifo.isEmpty())
        quoted.append(QStringLiteral("\"%1\"").arg(portoFaifo));
    const QString system = QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    if (!system.isEmpty() && system != portoFaifo)
        quoted.append(QStringLiteral("\"%1\"").arg(system));
    quoted.append(QStringLiteral("sans-serif"));
    quoted.removeDuplicates();
    return quoted.join(QStringLiteral(", "));
}

QString InterfaceUiFont::settingsLabel() {
    const QString family = resolvedFamily();
    if (family == QStringLiteral("Porto Faifo Sans"))
        return family;
    if (family.contains(QStringLiteral("SF Pro"), Qt::CaseInsensitive) ||
        family.contains(QStringLiteral("AppleSystemUIFont"), Qt::CaseInsensitive) ||
        family.startsWith(QStringLiteral(".SF")))
        return QStringLiteral("SF Pro");
    return QStringLiteral("System");
}

void InterfaceUiFont::apply(QApplication& application, const int pixelSize) {
    QFont font(resolvedFamily());
    font.setPixelSize(pixelSize);
    font.setWeight(QFont::Normal);
    application.setFont(font);

    // ThemeManager resolves and scales the compatibility sheet once. Rewriting
    // it here would rescale existing windows and override kit-owned label fonts.
    QFont tooltip = font;
    tooltip.setPixelSize(tooltipFontPixels());
    QToolTip::setFont(tooltip);
}

} // namespace faifocode
