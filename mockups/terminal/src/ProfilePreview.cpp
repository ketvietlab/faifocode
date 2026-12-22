// SPDX-License-Identifier: MPL-2.0
#include "ProfilePreview.h"

#include "FaifoAppearance.h"
#include "FaifoProfile.h"
#include "FaifoTokens.h"

#include <QPainter>
#include <QPainterPath>

#include <utility>

using namespace faifocode;

ColorScheme profileScheme(const MockProfile& profile) {
    const bool dark = profile.colorSchemeId.isEmpty()
                          ? faifo::Appearance::instance().theme() == faifo::Theme::Dark
                          : profile.colorSchemeId == QStringLiteral("builtin-dark");
    ColorScheme scheme = builtinColorScheme(dark ? SchemeKind::Dark : SchemeKind::Light);
    // FaifoTerm draws the built-in schemes on the page, not on the embedded panel's colour.
    scheme.terminal[QStringLiteral("bg")] =
        scheme.ui.value(QStringLiteral("chrome.pageBackground"));
    for (const auto& [role, color] : profile.colors.asKeyValueRange())
        scheme.terminal[role] = QColor(color);
    return scheme;
}

ProfilePreview::ProfilePreview(QWidget* parent) : QWidget(parent) {
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            qOverload<>(&QWidget::update));
}

void ProfilePreview::setProfile(const MockProfile& profile) {
    profile_ = profile;
    setFixedHeight(2 * 14 + 3 * profile.lineHeightPixels);
    update();
}

void ProfilePreview::paintEvent(QPaintEvent*) {
    const ColorScheme scheme = profileScheme(profile_);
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

    QFont font(profile_.fontFamily.isEmpty() ? faifo::Profile::current().monoFamily()
                                             : profile_.fontFamily);
    font.setPixelSize(profile_.fontSizePixels);
    painter.setFont(font);
    const QFontMetrics metrics(font);
    const int cell = metrics.horizontalAdvance(QLatin1Char('M'));
    using Run = std::pair<const char*, const char*>;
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
            painter.setPen(color(role));
            const QString run = QString::fromLatin1(text);
            painter.drawText(QRect(x, top, width(), profile_.lineHeightPixels),
                             Qt::AlignLeft | Qt::AlignVCenter, run);
            x += int(run.size()) * cell;
        }
        top += profile_.lineHeightPixels;
    }
    top -= profile_.lineHeightPixels;
    QRect cursor(x, top + 1, cell, profile_.lineHeightPixels - 2);
    if (profile_.cursor == MockProfile::Cursor::Bar)
        cursor.setWidth(2);
    else if (profile_.cursor == MockProfile::Cursor::Underline)
        cursor.setTop(cursor.bottom() - 1);
    painter.fillRect(cursor, color("cursor"));
}
