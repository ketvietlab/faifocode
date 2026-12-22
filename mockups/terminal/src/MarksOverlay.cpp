// SPDX-License-Identifier: MPL-2.0
#include "MarksOverlay.h"

#include "FaifoAppearance.h"
#include "FaifoTokens.h"
#include "terminal/TerminalView.h"

#include <QApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>

MarksOverlay::MarksOverlay(faifocode::TerminalView* view, int lineHeight)
    : QWidget(view->viewport()), view_(view), lineHeight_(lineHeight) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    view->viewport()->installEventFilter(this);
    setGeometry(view->viewport()->rect());
    show();
}

bool MarksOverlay::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Resize)
        setGeometry(view_->viewport()->rect());
    return QWidget::eventFilter(watched, event);
}

void MarksOverlay::paintEvent(QPaintEvent*) {
    constexpr int topPadding = 8; // TerminalView's.
    const faifo::Theme theme = faifo::Appearance::instance().theme();
    QColor bracket = faifo::Tokens::color(u"text-main", theme);
    bracket.setAlpha(120);
    const QColor accent = faifo::Tokens::color(u"accent", theme);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QStringList lines = view_->visibleText().split(QLatin1Char('\n'));
    for (int row = 0; row < lines.size(); ++row) {
        if (!lines.at(row).startsWith(QStringLiteral("$ ")))
            continue;
        const QRectF line(0, topPadding + row * lineHeight_, width(), lineHeight_);
        if (!lines.at(row).contains(QStringLiteral("ctest"))) {
            QPainterPath path;
            path.moveTo(7.5, line.top() + 4.5);
            path.lineTo(4.5, line.top() + 4.5);
            path.lineTo(4.5, line.bottom() - 4.5);
            path.lineTo(7.5, line.bottom() - 4.5);
            painter.strokePath(path, QPen(bracket, 1.0));
            continue;
        }
        // The bookmark: a ribbon in the gutter and its name at the end of the line.
        QPainterPath ribbon;
        ribbon.addPolygon(QPolygonF{{2.0, line.top() + 5},
                                    {8.0, line.top() + 5},
                                    {8.0, line.bottom() - 5},
                                    {5.0, line.bottom() - 8},
                                    {2.0, line.bottom() - 5}});
        ribbon.closeSubpath();
        painter.fillPath(ribbon, accent);
        const QString name = QStringLiteral("Green run");
        QFont font = QApplication::font();
        font.setPixelSize(12);
        painter.setFont(font);
        const qreal nameWidth = QFontMetrics(font).horizontalAdvance(name) + 12;
        const QRectF chip(line.right() - nameWidth - 10, line.top() + 2, nameWidth,
                          line.height() - 4);
        QColor fill = accent;
        fill.setAlpha(46);
        QPainterPath shape;
        shape.addRoundedRect(chip, 4, 4);
        painter.fillPath(shape, fill);
        painter.setPen(faifo::Tokens::color(u"text-main", theme));
        painter.drawText(chip, Qt::AlignCenter, name);
    }
}
