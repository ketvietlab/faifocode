// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionCard.h"

#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "attention/AttentionRow.h"
#include "teams/TeamPageParts.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace faifocode::attention {
namespace {

using team_page::px;
using team_page::Text;

// Labels longer than this get a row of their own.
constexpr qsizetype shortLabel = 44;

// One reply on its own row, whose words wrap.
class ReplyRow final : public QAbstractButton {
  public:
    ReplyRow(const Reply& reply, QWidget* parent)
        : QAbstractButton(parent), recommended_(reply.recommended) {
        setAttribute(Qt::WA_Hover);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Preferred);
        policy.setHeightForWidth(true);
        setSizePolicy(policy);
        auto* row = new QHBoxLayout(this);
        row->setContentsMargins(px(12), px(8), px(12), px(8));
        row->setSpacing(px(8));
        auto* label = textLine(reply.label, 13, recommended_ ? "accent-text" : "text-main", this);
        if (recommended_)
            label->setType(13, QFont::Medium);
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        row->addWidget(label, 1);
        if (recommended_) {
            auto* mark = textLine(Card::tr("Recommended"), 12, "accent-text", this);
            mark->setAttribute(Qt::WA_TransparentForMouseEvents);
            row->addWidget(mark, 0, Qt::AlignTop);
        }
    }

    [[nodiscard]] QSize sizeHint() const override { return layout()->sizeHint(); }
    [[nodiscard]] QSize minimumSizeHint() const override { return layout()->minimumSize(); }
    [[nodiscard]] bool hasHeightForWidth() const override { return true; }
    [[nodiscard]] int heightForWidth(const int width) const override {
        return layout()->heightForWidth(width);
    }

  protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF area = QRectF(rect()).adjusted(1, 1, -1, -1);
        painter.setOpacity(isEnabled() ? 1.0 : 0.45);
        painter.setPen(QPen(toneColor(recommended_ ? "accent-border" : "border-strong"), 1));
        QColor fill = recommended_ ? toneColor("accent-subtle") : QColor(Qt::transparent);
        if (isEnabled() && (underMouse() || isDown()) && !recommended_)
            fill = toneColor("surface-hover");
        painter.setBrush(fill);
        painter.drawRoundedRect(area, px(7), px(7));
        if (hasFocus()) {
            painter.setPen(QPen(toneColor("focus-border"), 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(area, px(7), px(7));
        }
    }

  private:
    bool recommended_;
};

// Smaller words beside the name stand on its baseline: a row can only top or centre them.
void seat(Text* text, const Text* name) {
    const QFontMetrics own(text->font());
    const int drop = QFontMetrics(name->font()).ascent() - own.ascent();
    text->setContentsMargins(0, drop, 0, 0);
    text->setFixedHeight(drop + own.height());
}

faifo::Button* button(const QString& text, const faifo::ButtonVariant variant, const char* name,
                      QWidget* parent) {
    auto* made = new faifo::Button(text, variant, parent);
    made->setObjectName(QString::fromLatin1(name));
    made->setControlSize(faifo::ControlSize::Small);
    return made;
}

} // namespace

Card::Card(const Entry& entry, const Fact& fact, const CardView& view, QWidget* parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("attentionCard"));
    setProperty("entryKey", entry.key);
    setProperty("factId", fact.id);
    setAccessibleName(
        entry.title.isEmpty() ? fact.title : QStringLiteral("%1: %2").arg(entry.title, fact.title));
    auto* row = new QHBoxLayout(this);
    const int padding = px(view.narrow ? 14 : 16);
    row->setContentsMargins(padding, padding, padding, padding);
    row->setSpacing(px(14));
    if (!view.narrow)
        row->addWidget(new Tile(fact.kind, this), 0, Qt::AlignTop);
    auto* column = new QVBoxLayout;
    column->setSpacing(px(4));
    row->addLayout(column, 1);

    auto* who = new QHBoxLayout;
    who->setSpacing(px(10));
    auto* name = textLine(entry.title, 13, "text-main", this, false);
    name->setObjectName(QStringLiteral("attentionEntryTitle"));
    name->setType(13, QFont::Medium);
    who->addWidget(name, 0, Qt::AlignTop);
    auto* where = textLine(view.where, 12, "text-secondary", this, false);
    where->setObjectName(QStringLiteral("attentionEntryMeta"));
    seat(where, name);
    who->addWidget(where, 1, Qt::AlignTop);
    bool old = false;
    const QString age = ageText(fact.at, QDateTime::currentMSecsSinceEpoch(), &old);
    if (!age.isEmpty()) {
        auto* waited = new Text(age, this, Text::Fit::Elide);
        waited->setObjectName(QStringLiteral("attentionAge"));
        // Whole and on one line in any width: the title and the place give way, by eliding.
        waited->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
        waited->setType(12);
        seat(waited, name);
        waited->setTone(old ? QStringLiteral("warning") : QStringLiteral("text-secondary"));
        waited->setToolTip(whenText(fact.at));
        who->addWidget(waited, 0, Qt::AlignTop);
        // The card may stay for days: its age moves without the list being built again.
        auto* tick = new QTimer(waited);
        connect(tick, &QTimer::timeout, waited, [waited, at = fact.at] {
            bool aged = false;
            waited->setText(ageText(at, QDateTime::currentMSecsSinceEpoch(), &aged));
            waited->setTone(aged ? QStringLiteral("warning") : QStringLiteral("text-secondary"));
        });
        tick->start(60000);
    }
    column->addLayout(who);

    auto* ask = textLine(fact.title, 14, "text-main", this);
    ask->setObjectName(QStringLiteral("attentionQuestion"));
    column->addWidget(ask);
    if (!fact.question.context.isEmpty()) {
        auto* more = textLine(fact.question.context, 13, "text-secondary", this);
        more->setObjectName(QStringLiteral("attentionContext"));
        column->addWidget(more);
    }
    if (fact.kind == Kind::Decision) {
        auto* tags = new QHBoxLayout;
        tags->setSpacing(px(6));
        tags->addWidget(new faifo::Badge(tr("Team decision %1").arg(fact.reference),
                                         faifo::BadgeTone::Neutral, this));
        if (!fact.question.blocks.isEmpty())
            tags->addWidget(new faifo::Badge(tr("Blocks %1").arg(fact.question.blocks),
                                             faifo::BadgeTone::Warning, this));
        tags->addStretch();
        column->addSpacing(px(4));
        column->addLayout(tags);
    }
    if (!view.state.notice.isEmpty()) {
        auto* notice = textLine(view.state.notice, 13, "warning", this);
        notice->setObjectName(QStringLiteral("attentionNotice"));
        column->addWidget(notice);
    }
    if (!view.state.error.isEmpty()) {
        auto* error = textLine(view.state.error, 13, "danger", this);
        error->setObjectName(QStringLiteral("attentionError"));
        column->addWidget(error);
    }
    column->addSpacing(px(8));
    const auto chosen =
        std::find_if(fact.question.replies.cbegin(), fact.question.replies.cend(),
                     [&view](const Reply& reply) { return reply.id == view.state.replyId; });
    if (view.canAnswer && chosen != fact.question.replies.cend()) {
        picked_ = true;
        column->addWidget(confirmation(entry, *chosen, view));
    } else {
        if (view.canAnswer && !fact.question.replies.isEmpty()) {
            column->addWidget(replies(fact, view));
            column->addSpacing(px(4));
        }
        column->addWidget(footer(entry, fact, view));
    }
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            qOverload<>(&QWidget::update));
}

QWidget* Card::replies(const Fact& fact, const CardView& view) {
    const bool column =
        view.narrow ||
        std::any_of(fact.question.replies.cbegin(), fact.question.replies.cend(),
                    [](const Reply& reply) { return reply.label.size() > shortLabel; });
    auto* box = new QWidget(this);
    QLayout* layout = nullptr;
    if (column) {
        auto* lines = new QVBoxLayout(box);
        lines->setContentsMargins(0, 0, 0, 0);
        lines->setSpacing(px(8));
        layout = lines;
    } else {
        layout = new team_page::Flow(box, px(8), px(8));
    }
    for (const Reply& reply : fact.question.replies) {
        QAbstractButton* choice = nullptr;
        if (column)
            choice = new ReplyRow(reply, box);
        else
            choice = button(
                reply.recommended ? tr("%1 · Recommended").arg(reply.label) : reply.label,
                reply.recommended ? faifo::ButtonVariant::Primary : faifo::ButtonVariant::Secondary,
                "attentionReply", box);
        choice->setObjectName(QStringLiteral("attentionReply"));
        choice->setProperty("replyId", reply.id);
        choice->setAccessibleName(reply.label);
        if (reply.recommended)
            choice->setAccessibleDescription(tr("Recommended"));
        choice->setEnabled(view.online);
        connect(choice, &QAbstractButton::clicked, this,
                [this, id = reply.id] { emit picked(id); });
        layout->addWidget(choice);
    }
    return box;
}

QWidget* Card::confirmation(const Entry& entry, const Reply& reply, const CardView& view) {
    auto* box = new team_page::Panel(this, true);
    box->setObjectName(QStringLiteral("attentionSendBox"));
    auto* column = new QVBoxLayout(box);
    column->setContentsMargins(px(14), px(12), px(14), px(12));
    column->setSpacing(px(4));
    column->addWidget(
        textLine(tr("This will be sent to %1").arg(entry.title), 13, "text-secondary", box));
    auto* words = textLine(tr("“%1”").arg(reply.text), 14, "text-main", box);
    words->setObjectName(QStringLiteral("attentionReplyText"));
    column->addWidget(words);
    column->addSpacing(px(8));
    auto* row = new QHBoxLayout;
    row->setSpacing(px(8));
    auto* send = button(view.state.sending ? tr("Sending…") : tr("Send reply"),
                        faifo::ButtonVariant::Primary, "attentionSend", box);
    send->setEnabled(view.online && !view.state.sending);
    connect(send, &QAbstractButton::clicked, this, &Card::sendRequested);
    row->addWidget(send);
    auto* cancel = button(tr("Cancel"), faifo::ButtonVariant::Secondary, "attentionCancel", box);
    cancel->setEnabled(!view.state.sending);
    connect(cancel, &QAbstractButton::clicked, this, &Card::cancelled);
    row->addWidget(cancel);
    row->addStretch();
    column->addLayout(row);
    return box;
}

QWidget* Card::footer(const Entry& entry, const Fact& fact, const CardView& view) {
    auto* box = new QWidget(this);
    auto* row = new QHBoxLayout(box);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(px(4));
    // A card without replies is answered where it was asked.
    const bool elsewhere = !view.canAnswer || fact.question.replies.isEmpty();
    auto* open = button(elsewhere ? tr("Answer in conversation") : tr("Open conversation"),
                        elsewhere ? faifo::ButtonVariant::Secondary : faifo::ButtonVariant::Ghost,
                        "attentionOpen", box);
    connect(open, &QAbstractButton::clicked, this, &Card::openRequested);
    if (!elsewhere)
        row->addStretch();
    row->addWidget(open);
    if (elsewhere)
        row->addStretch();
    if (fact.kind == Kind::Reply && view.canMarkDone) {
        auto* more = new faifo::IconButton(faifo::Icons::icon(u"more"),
                                           tr("More for %1").arg(entry.title), box);
        more->setObjectName(QStringLiteral("attentionMore"));
        more->setControlSize(faifo::ControlSize::Small);
        connect(more, &QAbstractButton::clicked, this, [this, more] {
            auto* menu = new QMenu(this);
            menu->setObjectName(QStringLiteral("attentionCardMenu"));
            menu->setAttribute(Qt::WA_DeleteOnClose);
            connect(menu->addAction(tr("Mark as done — put the question away without a reply")),
                    &QAction::triggered, this, &Card::markDoneRequested);
            menu->popup(more->mapToGlobal(QPoint(0, more->height())));
        });
        row->addWidget(more);
    }
    return box;
}

void Card::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape && picked_) {
        emit cancelled();
        return;
    }
    QWidget::keyPressEvent(event);
}

void Card::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(toneColor("panel-border"), 1));
    painter.setBrush(toneColor("panel-bg"));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), px(12), px(12));
}

} // namespace faifocode::attention
