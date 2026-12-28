#include "workspace/SidebarChrome.h"

#include "FaifoAppearance.h"
#include "FaifoRecipes.h"
#include "FaifoTokens.h"
#include "ui/TypeScale.h"

#include <QColor>
#include <QPainter>

namespace faifocode::sidebar_chrome {
namespace {

void followTheme(QWidget* widget) {
    QObject::connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, widget,
                     qOverload<>(&QWidget::update));
}

} // namespace

QColor color(const QStringView token) {
    return faifo::Tokens::color(token, faifo::Appearance::instance().theme());
}

QString scrollBarSheet(const int zoomPercent, const bool scrolling) {
    const QString handle = color(u"text-disabled").name(QColor::HexArgb);
    return TypeScale::apply(QStringLiteral(R"(
        QScrollBar:vertical { width: 5px; border: 0; background: transparent; }
        QScrollBar::handle:vertical { min-height: 24px; border-radius: 2px; background: %1; }
        QScrollBar::handle:vertical:hover { background: %2; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
    )"),
                            zoomPercent)
        .arg(scrolling ? handle : QStringLiteral("transparent"), handle);
}

Rule::Rule(QWidget* parent) : QWidget(parent) { followTheme(this); }

void Rule::paintEvent(QPaintEvent*) { QPainter(this).fillRect(rect(), color(u"panel-border")); }

IdentityButton::IdentityButton(QWidget* parent) : QToolButton(parent) {
    setAttribute(Qt::WA_Hover);
    followTheme(this);
}

void IdentityButton::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    if (underMouse() || isDown())
        painter.fillRect(rect(), color(u"surface-hover"));
    if (hasFocus()) {
        painter.setPen(QPen(color(u"accent-text"), 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }
}

void light(faifo::ButtonRecipe& recipe) {
    recipe.background = color(u"surface-hover");
    recipe.text = color(u"text-main");
}

TextButton::TextButton(QWidget* parent) : QPushButton(parent) {
    setAttribute(Qt::WA_Hover);
    setFlat(true);
    followTheme(this);
    const auto applyFont = [this] {
        QFont font = this->font();
        font.setPixelSize(qRound(faifo::Appearance::instance().scaled(12)));
        font.setWeight(QFont::Medium);
        setFont(font);
    };
    applyFont();
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this, applyFont);
}

void TextButton::setIndent(const int indent) {
    if (indent == indent_)
        return;
    indent_ = indent;
    updateGeometry();
    update();
}

QSize TextButton::sizeHint() const {
    return {indent_ + fontMetrics().horizontalAdvance(text()), fontMetrics().height()};
}

void TextButton::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setPen(color(underMouse() || isDown() ? u"text-main" : u"text-secondary"));
    const QRect area = rect().adjusted(indent_, 0, 0, 0);
    painter.drawText(area, Qt::AlignLeft | Qt::AlignVCenter,
                     fontMetrics().elidedText(text(), Qt::ElideRight, area.width()));
    if (hasFocus()) {
        painter.setPen(QPen(color(u"accent-text"), 1));
        painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }
}

} // namespace faifocode::sidebar_chrome
