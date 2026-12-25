#include "terminal_app/settings/ProfilePreview.h"

#include "terminal/TerminalTextColors.h"
#include "terminal_app/TerminalAppearance.h"
#include "ui/theme/ThemeSchemeController.h"

#include "FaifoTokens.h"

#include <QPainter>
#include <QPainterPath>

#include <utility>

namespace faifocode {

ProfilePreview::ProfilePreview(QWidget* parent) : QWidget(parent) {
    connect(terminalSchemes(), &ThemeSchemeController::applied, this,
            qOverload<>(&QWidget::update));
}

void ProfilePreview::setProfile(const TerminalProfile& profile) {
    profile_ = profile;
    setFixedHeight(2 * 14 + 3 * profile.lineHeightPixels);
    update();
}

void ProfilePreview::paintEvent(QPaintEvent*) {
    const ColorScheme scheme = terminalProfileScheme(profile_);
    const auto color = [&scheme](const char* role) {
        return scheme.terminal.value(QString::fromLatin1(role));
    };
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal radius = faifo::Tokens::px(u"radius-md");
    QPainterPath frame;
    frame.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    painter.fillPath(frame, color("bg"));
    painter.setPen(faifo::Tokens::color(u"border-default", faifo::Appearance::instance().theme()));
    painter.drawPath(frame);
    painter.setClipPath(frame);

    QFont font(terminalProfileFontFamily(profile_));
    font.setPixelSize(profile_.fontSizePixels);
    painter.setFont(font);
    const QFontMetrics metrics(font);
    const int cell = metrics.horizontalAdvance(QLatin1Char('M'));
    using Run = std::pair<const char*, const char*>;
    // The terminal shows its text in these colors too.
    TerminalTextColors textColors;
    const QColor page = blendedOver(color("bg"), palette().color(QPalette::Window));
    const QList<QList<Run>> lines{
        {{"fg", "$ git status --short --branch"}},
        {{"ansi2", "## develop"},
         {"fg", "..."},
         {"ansi1", "origin/develop"},
         {"ansi3", " [ahead 2]"}},
        {{"fg", "$ "}},
    };
    int top = 14;
    int x = 0;
    for (const QList<Run>& line : lines) {
        x = 16;
        for (const auto& [role, text] : line) {
            painter.setPen(textColors.readable(blendedOver(color(role), page), page));
            const QString run = QString::fromLatin1(text);
            painter.drawText(QRect(x, top, width(), profile_.lineHeightPixels),
                             Qt::AlignLeft | Qt::AlignVCenter, run);
            x += int(run.size()) * cell;
        }
        top += profile_.lineHeightPixels;
    }
    top -= profile_.lineHeightPixels;
    QRect cursor(x, top + 1, cell, profile_.lineHeightPixels - 2);
    if (profile_.cursorShape == TerminalCursorShape::Bar)
        cursor.setWidth(2);
    else if (profile_.cursorShape == TerminalCursorShape::Underline)
        cursor.setTop(cursor.bottom() - 1);
    painter.fillRect(cursor, color("cursor"));
}

} // namespace faifocode
