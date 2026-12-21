// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionRow.h"

#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"
#include "teams/TeamPageParts.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QMenu>
#include <QPainter>
#include <QVBoxLayout>

namespace faifocode::attention {
namespace {

using team_page::px;
using team_page::Text;

struct Mark final {
    QStringView icon;
    const char* tone;
};

Mark markOf(const Kind kind) {
    switch (kind) {
    case Kind::Question:
    case Kind::Reply:
    case Kind::Decision:
        return {u"chat", "accent-text"};
    case Kind::Error:
        return {u"warning", "danger"};
    case Kind::Job:
        return {u"terminal", "danger"};
    case Kind::PullRequest:
        return {u"pull-request", "warning"};
    case Kind::Result:
        break;
    }
    return {u"check", "success"};
}

QColor token(const char* name) {
    return faifo::Tokens::color(QString::fromLatin1(name), faifo::Appearance::instance().theme());
}

// The symbol of a fact in its tone, as wide as its column.
class FactIcon final : public QWidget {
  public:
    FactIcon(const Kind kind, QWidget* parent) : QWidget(parent), mark_(markOf(kind)) {
        setFixedSize(px(16), px(18));
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        const QSize size(px(16), px(16));
        QPixmap symbol = faifo::Icons::icon(mark_.icon).pixmap(size, devicePixelRatioF());
        QPainter tint(&symbol);
        tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
        tint.fillRect(symbol.rect(), token(mark_.tone));
        tint.end();
        QPainter(this).drawPixmap(QRect(QPoint(0, (height() - size.height()) / 2), size), symbol);
    }

  private:
    Mark mark_;
};

Text* line(const QString& value, const qreal pixels, const char* tone, QWidget* parent,
           const Text::Fit fit = Text::Fit::Wrap) {
    auto* text = new Text(value, parent, fit);
    text->setType(pixels);
    text->setTone(QString::fromLatin1(tone));
    text->setAttribute(Qt::WA_TransparentForMouseEvents);
    return text;
}

} // namespace

QString whenText(const qint64 at) {
    if (at <= 0)
        return {};
    return team_page::shortDateTime(
        QDateTime::fromMSecsSinceEpoch(at).toUTC().toString(Qt::ISODateWithMs));
}

FactButton::FactButton(const Entry& entry, const Fact& fact, const bool online, QWidget* parent)
    : QAbstractButton(parent), factId_(fact.id) {
    setObjectName(QStringLiteral("attentionFact"));
    setProperty("factId", fact.id);
    setAttribute(Qt::WA_Hover);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(px(14), px(6), px(8), px(6));
    row->setSpacing(px(12));
    row->addWidget(new FactIcon(fact.kind, this), 0, Qt::AlignTop);
    auto* lines = new QVBoxLayout;
    lines->setSpacing(px(2));
    row->addLayout(lines, 1);
    auto* title = line(fact.title, 13, "text-main", this);
    title->setObjectName(QStringLiteral("attentionFactTitle"));
    title->setMaximumLines(3);
    lines->addWidget(title);
    QStringList detail;
    if (!fact.detail.isEmpty())
        detail.append(fact.detail);
    if (fact.stale)
        detail.append(tr("Last known, GitHub could not be read"));
    const QString when = whenText(fact.at);
    if (!when.isEmpty())
        detail.append(when);
    if (!detail.isEmpty()) {
        auto* more = line(detail.join(QStringLiteral(" · ")), 12, "text-secondary", this);
        more->setObjectName(QStringLiteral("attentionFactDetail"));
        more->setMaximumLines(3);
        lines->addWidget(more);
    }
    if (fact.dismissible) {
        auto* dismiss = new faifo::Button(tr("Dismiss"), faifo::ButtonVariant::Ghost, this);
        dismiss->setObjectName(QStringLiteral("attentionDismiss"));
        dismiss->setControlSize(faifo::ControlSize::Small);
        dismiss->setAccessibleName(tr("Dismiss %1").arg(fact.title));
        // What an offline machine shows is old; putting it away waits until it is read again.
        dismiss->setEnabled(online);
        dismiss->setToolTip(online ? tr("Remove this failure from Attention on this computer")
                                   : tr("%1 is offline").arg(entry.machineName));
        connect(dismiss, &QAbstractButton::clicked, this, &FactButton::dismissed);
        row->addWidget(dismiss, 0, Qt::AlignTop);
    }
    setAccessibleName(
        entry.title.isEmpty() ? fact.title : QStringLiteral("%1: %2").arg(entry.title, fact.title));
    setAccessibleDescription(detail.join(QStringLiteral(", ")));
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            qOverload<>(&QWidget::update));
}

QSize FactButton::sizeHint() const { return layout()->sizeHint(); }

QSize FactButton::minimumSizeHint() const { return layout()->minimumSize(); }

int FactButton::heightForWidth(const int width) const { return layout()->heightForWidth(width); }

void FactButton::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF area = QRectF(rect()).adjusted(px(4) + 0.5, 0.5, -px(4) - 0.5, -0.5);
    if (underMouse() || isDown()) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(token("surface-hover"));
        painter.drawRoundedRect(area, px(6), px(6));
    }
    if (hasFocus()) {
        painter.setPen(QPen(token("focus-border"), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(area.adjusted(1, 1, -1, -1), px(6), px(6));
    }
}

EntryRow::EntryRow(const Entry& entry, const bool online, const bool ruled, QWidget* parent)
    : QWidget(parent), entryKey_(entry.key), ruled_(ruled) {
    setObjectName(QStringLiteral("attentionEntry"));
    setProperty("entryKey", entry.key);
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, px(12), 0, px(8));
    column->setSpacing(px(2));
    auto* heading = new QVBoxLayout;
    heading->setContentsMargins(px(42), 0, px(14), px(2));
    heading->setSpacing(px(2));
    auto* title = line(entry.title, 14, "text-main", this, Text::Fit::Elide);
    title->setObjectName(QStringLiteral("attentionEntryTitle"));
    title->setType(14, QFont::Medium);
    title->setAttribute(Qt::WA_TransparentForMouseEvents, false); // its tooltip has the full title
    heading->addWidget(title);
    QStringList where;
    if (!entry.number.isEmpty())
        where.append(QStringLiteral("#%1").arg(entry.number));
    if (!entry.teamName.isEmpty() && entry.teamName != entry.title)
        where.append(entry.teamName);
    if (!entry.repositoryName.isEmpty())
        where.append(entry.repositoryName);
    where.append(online ? entry.machineName : tr("%1 (offline)").arg(entry.machineName));
    auto* meta = line(where.join(QStringLiteral(" · ")), 12, "text-secondary", this);
    meta->setObjectName(QStringLiteral("attentionEntryMeta"));
    heading->addWidget(meta);
    column->addLayout(heading);
    for (const Fact& fact : entry.facts) {
        auto* button = new FactButton(entry, fact, online, this);
        connect(button, &QAbstractButton::clicked, this, [this, button, entry, fact] {
            if (entry.choices.size() > 1)
                choose(button, entry, fact);
            else
                emit opened(entryKey_, fact.id, {});
        });
        connect(button, &FactButton::dismissed, this,
                [this, id = fact.id] { emit dismissed(entryKey_, id); });
        column->addWidget(button);
    }
}

void EntryRow::choose(FactButton* button, const Entry& entry, const Fact& fact) {
    auto* menu = new QMenu(this);
    menu->setObjectName(QStringLiteral("attentionChoices"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    for (const Choice& choice : entry.choices)
        connect(menu->addAction(faifo::Icons::icon(u"chat"), choice.label), &QAction::triggered,
                this, [this, id = fact.id, session = choice.sessionId] {
                    emit opened(entryKey_, id, session);
                });
    menu->popup(button->mapToGlobal(QPoint(px(42), button->height())));
}

void EntryRow::paintEvent(QPaintEvent*) {
    if (ruled_)
        QPainter(this).fillRect(QRect(0, 0, width(), 1), token("panel-border"));
}

} // namespace faifocode::attention
