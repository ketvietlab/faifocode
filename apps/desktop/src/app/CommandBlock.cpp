#include "app/CommandBlock.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoProfile.h"
#include "FaifoRichRecipes.h"
#include "FaifoTokens.h"
#include "ui/ChromeGeometry.h"
#include "ui/InterfaceZoom.h"

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

#include <utility>

namespace faifocode {

QFont commandFont(const QFont& base) {
    QFont font = base;
    const QString family = faifo::Profile::current().monoFamily();
    if (!family.isEmpty())
        font.setFamily(family);
    font.setStyleHint(QFont::Monospace);
    return font;
}

QFrame* commandBlock(const QString& command, QWidget* parent, std::function<void()> copied) {
    // The mock's FaifoCodeBlock: the code block recipe's padding, and Copy in the corner.
    const faifo::CodeBlockRecipe recipe =
        faifo::codeBlockRecipe(faifo::Appearance::instance().theme());
    const int padding = qRound(recipe.padding);
    auto* block = new QFrame(parent);
    block->setObjectName(QStringLiteral("providerSetupCommand"));
    auto* layout = new QHBoxLayout(block);
    // Copy sits half a padding from the corner; the code keeps the full padding.
    chrome_geometry::margins(layout, padding, padding / 2, padding / 2, padding / 2);
    chrome_geometry::spacing(layout, 8);
    auto* code = new QLabel(command, block);
    code->setObjectName(QStringLiteral("providerSetupCommandText"));
    code->setTextFormat(Qt::PlainText);
    code->setWordWrap(true);
    code->setFont(commandFont(parent->font()));
    code->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto* column = new QVBoxLayout;
    chrome_geometry::margins(column, 0, padding - padding / 2, 0, padding - padding / 2);
    column->addWidget(code);
    layout->addLayout(column, 1);
    auto* copy = new faifo::IconButton(
        faifo::Icons::icon(u"copy"),
        QCoreApplication::translate("faifocode::ProviderSetupCard", "Copy %1").arg(command), block);
    copy->setObjectName(QStringLiteral("providerSetupCopy"));
    copy->setVariant(faifo::ButtonVariant::Ghost);
    copy->setControlSize(faifo::ControlSize::Small);
    QObject::connect(copy, &QAbstractButton::clicked, block, [command, copied = std::move(copied)] {
        QApplication::clipboard()->setText(command);
        if (copied)
            copied();
    });
    layout->addWidget(copy, 0, Qt::AlignTop);
    return block;
}

QString commandBlockStyle() {
    const auto theme = faifo::Appearance::instance().theme();
    const auto color = [theme](QStringView name) {
        return faifo::Tokens::color(name, theme).name(QColor::HexArgb);
    };
    return QStringLiteral("QFrame#providerSetupCommand { background:%1; border:1px solid %2; "
                          "border-radius:%3px; }"
                          "QLabel#providerSetupCommandText { color:%4; background:transparent; }")
        .arg(color(u"panel-bg-subtle"), color(u"panel-border"))
        .arg(InterfaceZoomMetrics::geometry(qRound(faifo::codeBlockRecipe(theme).radius),
                                            InterfaceZoomMetrics::current()))
        .arg(color(u"text-main"));
}

} // namespace faifocode
