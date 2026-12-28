// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionRow.h"

#include "FaifoAppearance.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"
#include "teams/TeamPageParts.h"

#include <QDateTime>
#include <QPainter>
#include <QVBoxLayout>

#include <algorithm>

namespace faifocode::attention {
namespace {

using team_page::px;
using team_page::Text;

struct Mark final {
    QStringView icon;
    const char* tone;
    const char* background;
};

Mark markOf(const Kind kind) {
    switch (kind) {
    case Kind::Question:
    case Kind::Reply:
    case Kind::Decision:
        return {u"chat", "accent-text", "accent-subtle"};
    case Kind::Error:
        return {u"warning", "danger", "danger-bg"};
    case Kind::Job:
        return {u"terminal", "danger", "danger-bg"};
    case Kind::PullRequest:
        return {u"pull-request", "warning", "warning-bg"};
    case Kind::Result:
        break;
    }
    return {u"check", "success", "success-bg"};
}

} // namespace

QColor toneColor(const char* name) {
    return faifo::Tokens::color(QString::fromLatin1(name), faifo::Appearance::instance().theme());
}

Text* textLine(const QString& value, const qreal pixels, const char* tone, QWidget* parent,
               const bool wraps) {
    auto* text = new Text(value, parent, wraps ? Text::Fit::Wrap : Text::Fit::Elide);
    text->setType(pixels);
    text->setTone(QString::fromLatin1(tone));
    return text;
}

QString whenText(const qint64 at) {
    if (at <= 0)
        return {};
    return team_page::shortDateTime(
        QDateTime::fromMSecsSinceEpoch(at).toUTC().toString(Qt::ISODateWithMs));
}

QString ageText(const qint64 at, const qint64 now, bool* old) {
    *old = false;
    if (at <= 0)
        return {};
    const qint64 minutes = std::max<qint64>(1, (now - at) / 60000);
    if (minutes < 60)
        return FactButton::tr("%1 min").arg(minutes);
    if (minutes < 24 * 60)
        return FactButton::tr("%1 h").arg(minutes / 60);
    const qint64 days = minutes / (24 * 60);
    if (days < 2)
        return FactButton::tr("1 day");
    *old = true;
    return FactButton::tr("Waiting %1 days").arg(days);
}

Tile::Tile(const Kind kind, QWidget* parent) : QWidget(parent), kind_(kind) {
    setFixedSize(px(32), px(32));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            qOverload<>(&QWidget::update));
}

void Tile::paintEvent(QPaintEvent*) {
    const Mark mark = markOf(kind_);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(toneColor(mark.background));
    painter.drawRoundedRect(rect(), px(9), px(9));
    const QSize size(px(16), px(16));
    QPixmap symbol = faifo::Icons::icon(mark.icon).pixmap(size, devicePixelRatioF());
    QPainter tint(&symbol);
    tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
    tint.fillRect(symbol.rect(), toneColor(mark.tone));
    tint.end();
    painter.drawPixmap(QRect((width() - size.width()) / 2, (height() - size.height()) / 2,
                             size.width(), size.height()),
                       symbol);
}

FactButton::FactButton(const QString& title, const QString& detail, const QString& factId,
                       QWidget* parent)
    : QAbstractButton(parent) {
    setObjectName(QStringLiteral("attentionFact"));
    setProperty("factId", factId);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    auto* lines = new QVBoxLayout(this);
    lines->setContentsMargins(px(4), px(2), px(4), px(2));
    lines->setSpacing(px(1));
    auto* heading = textLine(title, 13, "text-main", this);
    heading->setObjectName(QStringLiteral("attentionFactTitle"));
    heading->setType(13, QFont::Medium);
    heading->setMaximumLines(3);
    heading->setAttribute(Qt::WA_TransparentForMouseEvents);
    lines->addWidget(heading);
    if (!detail.isEmpty()) {
        auto* more = textLine(detail, 12.5, "text-secondary", this);
        more->setObjectName(QStringLiteral("attentionFactDetail"));
        more->setMaximumLines(3);
        more->setAttribute(Qt::WA_TransparentForMouseEvents);
        lines->addWidget(more);
    }
    setAccessibleName(title);
    setAccessibleDescription(detail);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            qOverload<>(&QWidget::update));
}

QSize FactButton::sizeHint() const { return layout()->sizeHint(); }

QSize FactButton::minimumSizeHint() const { return layout()->minimumSize(); }

int FactButton::heightForWidth(const int width) const { return layout()->heightForWidth(width); }

void FactButton::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF area = QRectF(rect()).adjusted(1, 1, -1, -1);
    if (underMouse() || isDown()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(toneColor("surface-hover"));
        painter.drawRoundedRect(area, px(6), px(6));
    }
    if (hasFocus()) {
        painter.setPen(QPen(toneColor("focus-border"), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(area, px(6), px(6));
    }
}

ListRow::ListRow(const bool ruled, QWidget* parent) : QWidget(parent), ruled_(ruled) {}

void ListRow::paintEvent(QPaintEvent*) {
    if (ruled_)
        QPainter(this).fillRect(QRect(0, 0, width(), 1), toneColor("panel-border"));
}

} // namespace faifocode::attention
