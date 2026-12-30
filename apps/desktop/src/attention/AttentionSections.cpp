// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionPage.h"

#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "attention/AttentionRow.h"
#include "teams/TeamPageParts.h"

#include <QHBoxLayout>
#include <QMainWindow>
#include <QVBoxLayout>

#include <algorithm>

namespace faifocode::attention {
namespace {

using team_page::px;
using team_page::Text;

QString joined(const QStringList& parts) {
    QStringList said = parts;
    said.removeAll(QString{});
    return said.join(QStringLiteral(" · "));
}

faifo::Button* quietButton(const QString& text, const char* name, QWidget* parent) {
    auto* button = new faifo::Button(text, faifo::ButtonVariant::Ghost, parent);
    button->setObjectName(QString::fromLatin1(name));
    button->setControlSize(faifo::ControlSize::Small);
    return button;
}

// The title of a section with its count; the caller adds what goes at the end of the line.
QHBoxLayout* sectionHeading(QVBoxLayout* section, const QString& title, const int count,
                            const bool accent, QWidget* parent) {
    auto* line = new QHBoxLayout;
    line->setSpacing(px(8));
    auto* text = new Text(title, parent, Text::Fit::Elide);
    text->setObjectName(QStringLiteral("attentionGroupTitle"));
    text->setType(13, QFont::DemiBold);
    line->addWidget(text);
    if (count > 0)
        line->addWidget(new faifo::Badge(
            QString::number(count), accent ? faifo::BadgeTone::Accent : faifo::BadgeTone::Neutral,
            parent));
    line->addStretch();
    section->addLayout(line);
    return line;
}

team_page::Panel* listPanel(QVBoxLayout* section, const Group group, QWidget* parent) {
    auto* panel = new team_page::Panel(parent);
    panel->setObjectName(QStringLiteral("attentionList"));
    panel->setProperty("group", static_cast<int>(group));
    section->addWidget(panel);
    auto* rows = new QVBoxLayout(panel);
    rows->setContentsMargins(px(1), px(1), px(1), px(1));
    rows->setSpacing(0);
    return panel;
}

} // namespace

QString Page::where(const Entry& entry) const {
    QStringList parts;
    if (!entry.number.isEmpty())
        parts.append(QStringLiteral("#%1").arg(entry.number));
    if (!entry.teamName.isEmpty() && entry.teamName != entry.title)
        parts.append(entry.teamName);
    parts.append(entry.repositoryName);
    if (!board_.isOnline(entry.machineId))
        parts.append(tr("%1 (offline)").arg(entry.machineName));
    else if (board_.machines().size() > 1)
        parts.append(entry.machineName);
    return joined(parts);
}

// The workbench the page is in: the board prefers it for what the page opens.
QWidget* Page::workbench() {
    for (QWidget* widget = this; widget != nullptr; widget = widget->parentWidget())
        if (qobject_cast<QMainWindow*>(widget) != nullptr)
            return widget;
    return nullptr;
}

void Page::buildReplies(QVBoxLayout* column, const QList<Members>& members, const int count) {
    auto* body = column->parentWidget();
    auto* section = new QVBoxLayout;
    section->setSpacing(px(12));
    sectionHeading(section, tr("Needs reply"), count, true, body);
    for (const Members& member : members) {
        const Entry& entry = member.entry;
        for (const Fact& fact : member.facts) {
            const QString key = entry.key + u'\n' + fact.id;
            CardView view{.online = board_.isOnline(entry.machineId),
                          .narrow = !roomy_,
                          .where = where(entry)};
            const bool replies = !fact.question.replies.isEmpty();
            // An offline machine keeps showing what could be answered, disabled.
            view.canAnswer = replies && (!view.online || board_.canAnswer(entry.key));
            view.canMarkDone = view.online && board_.canMarkDone(entry.key);
            if (const auto pending = pending_.constFind(key); pending != pending_.cend())
                view.state = pending->state;
            auto* card = new Card(entry, fact, view, body);
            connect(card, &Card::picked, this,
                    [this, entry, fact](const QString& reply) { pick(entry, fact, reply); });
            connect(card, &Card::cancelled, this, [this, key] { cancel(key); });
            connect(card, &Card::sendRequested, this, [this, key] { send(key); });
            connect(card, &Card::openRequested, this,
                    [this, entry, fact, card] { open(entry, fact, card); });
            connect(card, &Card::markDoneRequested, this,
                    [this, entry, fact] { markDone(entry, fact); });
            section->addWidget(card);
        }
    }
    for (const Finished& done : std::as_const(finished_)) {
        auto* line = new QWidget(body);
        line->setObjectName(QStringLiteral("attentionDone"));
        line->setProperty("entryKey", done.destination.entry.key);
        line->setProperty("factId", done.destination.fact.id);
        auto* row = new QHBoxLayout(line);
        row->setContentsMargins(px(16), px(4), px(8), px(4));
        row->setSpacing(px(10));
        auto* words =
            textLine(joined({done.text, done.destination.entry.title}), 13, "text-secondary", line);
        words->setObjectName(QStringLiteral("attentionDoneText"));
        row->addWidget(words, 1);
        auto* see = quietButton(tr("Open conversation"), "attentionOpen", line);
        connect(see, &QAbstractButton::clicked, this,
                [this, destination = done.destination] { board_.open(destination, workbench()); });
        row->addWidget(see);
        section->addWidget(line);
    }
    column->addLayout(section);
}

void Page::buildReviews(QVBoxLayout* column, const QList<Members>& members) {
    auto* body = column->parentWidget();
    auto* section = new QVBoxLayout;
    section->setSpacing(px(8));
    sectionHeading(section, tr("Needs review"), static_cast<int>(members.size()), false, body);
    auto* panel = listPanel(section, Group::NeedsReview, body);
    auto* rows = static_cast<QVBoxLayout*>(panel->layout());
    bool ruled = false;
    for (const Members& member : members) {
        rows->addWidget(member.facts.size() > 1 ? reviewGroup(member, ruled, panel)
                                                : reviewRow(member, ruled, panel));
        ruled = true;
    }
    column->addLayout(section);
}

QWidget* Page::reviewRow(const Members& member, const bool ruled, QWidget* parent) {
    const Entry& entry = member.entry;
    const Fact& fact = member.facts.constFirst();
    auto* line = new ListRow(ruled, parent);
    line->setObjectName(QStringLiteral("attentionRow"));
    line->setProperty("entryKey", entry.key);
    line->setProperty("factId", fact.id);
    auto* row = new QHBoxLayout(line);
    row->setContentsMargins(px(16), px(10), px(10), px(10));
    row->setSpacing(px(14));
    if (roomy_)
        row->addWidget(new Tile(fact.kind, line), 0, Qt::AlignTop);
    auto* lines = new QVBoxLayout;
    lines->setSpacing(px(4));
    row->addLayout(lines, 1);
    const QString stale = fact.stale ? tr("Last known, GitHub could not be read") : QString{};
    const QString detail =
        joined({entry.title != fact.title ? entry.title : QString{}, where(entry), stale});
    auto* words = new FactButton(fact.title, detail, fact.id, line);
    words->setAccessibleDescription(joined({fact.detail, detail}));
    connect(words, &QAbstractButton::clicked, this,
            [this, entry, fact, words] { open(entry, fact, words); });
    lines->addWidget(words);
    if (!fact.tags.isEmpty()) {
        auto* tags = new QHBoxLayout;
        tags->setContentsMargins(px(4), 0, 0, 0);
        tags->setSpacing(px(6));
        for (const Tag& tag : fact.tags)
            tags->addWidget(
                new faifo::Badge(tag.text,
                                 tag.tone == Tag::Tone::Danger    ? faifo::BadgeTone::Danger
                                 : tag.tone == Tag::Tone::Warning ? faifo::BadgeTone::Warning
                                                                  : faifo::BadgeTone::Neutral,
                                 line));
        tags->addStretch();
        lines->addLayout(tags);
    }
    return line;
}

QWidget* Page::reviewGroup(const Members& member, const bool ruled, QWidget* parent) {
    const Entry& entry = member.entry;
    const bool shown = expanded_.contains(entry.key);
    const int count = static_cast<int>(member.facts.size());
    qint64 latest = 0;
    for (const Fact& fact : member.facts)
        latest = std::max(latest, fact.at);
    // Only pull requests are reviewed, so a conversation with several of them folds.
    const QString summary = tr("%1 pull requests need review").arg(count);
    const QString when = whenText(latest);

    auto* group = new ListRow(ruled, parent);
    group->setObjectName(QStringLiteral("attentionRow"));
    group->setProperty("entryKey", entry.key);
    auto* column = new QVBoxLayout(group);
    column->setContentsMargins(px(16), px(10), px(10), px(10));
    column->setSpacing(px(6));
    auto* head = new QHBoxLayout;
    head->setSpacing(px(14));
    column->addLayout(head);
    if (roomy_)
        head->addWidget(new Tile(Kind::PullRequest, group), 0, Qt::AlignTop);
    auto* words = new FactButton(
        entry.title, joined({summary, when.isEmpty() ? QString{} : tr("latest %1").arg(when)}), {},
        group);
    words->setObjectName(QStringLiteral("attentionGroupHead"));
    head->addWidget(words, 1);
    const auto toggle = [this, key = entry.key] {
        if (!expanded_.remove(key))
            expanded_.insert(key);
        scheduleRebuild();
    };
    connect(words, &QAbstractButton::clicked, this, toggle);
    auto* more =
        new faifo::IconButton(faifo::Icons::icon(shown ? u"chevron-down" : u"chevron-right"),
                              shown ? tr("Hide pull requests of %1").arg(entry.title)
                                    : tr("Show pull requests of %1").arg(entry.title),
                              group);
    more->setObjectName(QStringLiteral("attentionExpand"));
    more->setControlSize(faifo::ControlSize::Small);
    connect(more, &QAbstractButton::clicked, this, toggle);
    head->addWidget(more, 0, Qt::AlignVCenter);
    if (!shown)
        return group;
    bool parted = false;
    for (const Fact& fact : member.facts) {
        auto* item = new ListRow(parted, group);
        item->setProperty("factId", fact.id);
        auto* row = new QHBoxLayout(item);
        row->setContentsMargins(px(roomy_ ? 46 : 0), px(4), 0, px(2));
        row->setSpacing(px(10));
        auto* request =
            new FactButton(fact.title, joined({fact.detail, whenText(fact.at)}), fact.id, item);
        connect(request, &QAbstractButton::clicked, this,
                [this, entry, fact, request] { open(entry, fact, request); });
        row->addWidget(request, 1);
        column->addWidget(item);
        parted = true;
    }
    return group;
}

void Page::buildResults(QVBoxLayout* column, const QList<Members>& members) {
    auto* body = column->parentWidget();
    auto* section = new QVBoxLayout;
    section->setSpacing(px(8));
    auto* heading = sectionHeading(section, tr("Unread results"), static_cast<int>(members.size()),
                                   false, body);
    QStringList readable;
    for (const Members& member : members)
        if (board_.canMarkRead(member.entry.key))
            readable.append(member.entry.key);
    if (!readable.isEmpty()) {
        auto* all = quietButton(tr("Mark all as read"), "attentionMarkAllRead", body);
        connect(all, &QAbstractButton::clicked, this, [this, readable] {
            for (const QString& key : readable)
                board_.markRead(key);
        });
        heading->addWidget(all);
    }
    auto* panel = listPanel(section, Group::Results, body);
    auto* rows = static_cast<QVBoxLayout*>(panel->layout());
    bool ruled = false;
    for (const Members& member : members) {
        const Entry& entry = member.entry;
        const Fact& fact = member.facts.constFirst();
        auto* line = new ListRow(ruled, panel);
        ruled = true;
        line->setObjectName(QStringLiteral("attentionRow"));
        line->setProperty("entryKey", entry.key);
        line->setProperty("factId", fact.id);
        auto* row = new QHBoxLayout(line);
        row->setContentsMargins(px(16), px(10), px(10), px(10));
        row->setSpacing(px(14));
        if (roomy_)
            row->addWidget(new Tile(fact.kind, line), 0, Qt::AlignTop);
        auto* words = new FactButton(entry.title.isEmpty() ? fact.title : entry.title,
                                     joined({where(entry), whenText(fact.at)}), fact.id, line);
        connect(words, &QAbstractButton::clicked, this,
                [this, entry, fact, words] { open(entry, fact, words); });
        row->addWidget(words, 1);
        if (board_.canMarkRead(entry.key)) {
            auto* read = quietButton(tr("Mark as read"), "attentionMarkRead", line);
            read->setAccessibleName(tr("Mark %1 as read").arg(entry.title));
            connect(read, &QAbstractButton::clicked, this,
                    [this, key = entry.key] { board_.markRead(key); });
            row->addWidget(read, 0, Qt::AlignVCenter);
        }
        rows->addWidget(line);
    }
    column->addLayout(section);
}

} // namespace faifocode::attention
