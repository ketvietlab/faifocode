// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionPage.h"

#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoEmptyState.h"
#include "FaifoSegmentedControl.h"
#include "FaifoSelect.h"
#include "attention/AttentionRow.h"
#include "teams/TeamPageParts.h"

#include <QHBoxLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <utility>

namespace faifocode::attention {
namespace {

using team_page::px;
using team_page::Text;

constexpr int columnWidth = 880;
// Below this the page keeps to small margins.
constexpr int roomyWidth = 640;
constexpr std::array groups{Group::NeedsReply, Group::NeedsReview, Group::Results};

QString groupTitle(const Group group) {
    switch (group) {
    case Group::NeedsReply:
        return Page::tr("Needs reply");
    case Group::NeedsReview:
        return Page::tr("Needs review");
    case Group::Results:
        break;
    }
    return Page::tr("Unread results");
}

QString repositoryKey(const Entry& entry) { return entry.machineId + u'\n' + entry.repository; }

} // namespace

Page::Page(Board& board, QWidget* parent)
    : QWidget(parent), board_(board), scroll_(new QScrollArea(this)) {
    setObjectName(QStringLiteral("attentionPage"));
    setAccessibleName(tr("Attention"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    scroll_->setObjectName(QStringLiteral("attentionScroll"));
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(scroll_);
    setFocusProxy(scroll_);
    connect(&board_, &Board::changed, this, &Page::scheduleRebuild);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::zoomChanged, this,
            &Page::scheduleRebuild);
    connect(&faifo::Appearance::instance(), &faifo::Appearance::themeChanged, this,
            &Page::scheduleRebuild);
    rebuild();
}

void Page::setFilter(const Filter& filter) {
    if (filter_ == filter)
        return;
    filter_ = filter;
    rebuild();
}

bool Page::roomy() const { return width() >= px(roomyWidth); }

void Page::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (roomy() != roomy_)
        scheduleRebuild();
}

void Page::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (roomy() != roomy_)
        scheduleRebuild();
}

// A control that changes the list is among the widgets the change deletes, and the board often
// reports twice in one turn: the list is built again once the handler returned.
void Page::scheduleRebuild() {
    if (std::exchange(rebuildPending_, true))
        return;
    QTimer::singleShot(0, this, [this] {
        if (rebuildPending_)
            rebuild();
    });
}

bool Page::matches(const Entry& entry) const {
    return (filter_.machineId.isEmpty() || entry.machineId == filter_.machineId) &&
           (filter_.repository.isEmpty() || entry.repository == filter_.repository) &&
           (!filter_.group || entry.group() == *filter_.group);
}

void Page::rebuild() {
    rebuildPending_ = false;
    roomy_ = roomy();
    const int position = scroll_->verticalScrollBar()->value();
    // The keyboard stays on the same fact, or on the same control above the list.
    QString focusName;
    QString focusEntry;
    QString focusFact;
    if (const QWidget* focus = focusWidget();
        focus != nullptr && focus != scroll_ && focus->hasFocus()) {
        focusName = focus->objectName();
        for (const QWidget* at = focus; at != nullptr && at != this; at = at->parentWidget()) {
            if (focusFact.isEmpty())
                focusFact = at->property("factId").toString();
            if (focusEntry.isEmpty())
                focusEntry = at->property("entryKey").toString();
        }
    }
    const QList<Entry> all = board_.entries();
    QList<Entry> shown;
    std::copy_if(all.cbegin(), all.cend(), std::back_inserter(shown),
                 [this](const Entry& entry) { return matches(entry); });

    auto* content = new QWidget;
    content->setObjectName(QStringLiteral("attentionContent"));
    auto* centred = new QHBoxLayout(content);
    const int side = px(roomy_ ? 24 : 14);
    centred->setContentsMargins(side, px(roomy_ ? 28 : 18), side, px(28));
    auto* body = new QWidget(content);
    body->setObjectName(QStringLiteral("attentionColumn"));
    body->setMaximumWidth(px(columnWidth));
    centred->addWidget(body);
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(px(16));

    auto* heading = new QVBoxLayout;
    heading->setSpacing(px(4));
    auto* title = new Text(tr("Attention"), body);
    title->setObjectName(QStringLiteral("attentionTitle"));
    title->setType(22, QFont::DemiBold);
    heading->addWidget(title);
    auto* about = new Text(tr("Questions, failures and finished work that wait for you. Opening "
                              "one does not answer it."),
                           body);
    about->setTone(QStringLiteral("text-secondary"));
    heading->addWidget(about);
    column->addLayout(heading);

    buildControls(column, all);
    buildOffline(column);
    if (shown.isEmpty())
        buildEmpty(column, !all.isEmpty());
    else
        buildGroups(column, shown);
    column->addStretch();

    scroll_->setWidget(content); // deletes the previous content
    content->adjustSize();
    scroll_->verticalScrollBar()->setValue(position);
    if (focusName.isEmpty())
        return;
    QWidget* target = nullptr;
    for (QWidget* candidate : content->findChildren<QWidget*>(focusName)) {
        QString entry;
        QString fact;
        for (const QWidget* at = candidate; at != nullptr && at != this; at = at->parentWidget()) {
            if (fact.isEmpty())
                fact = at->property("factId").toString();
            if (entry.isEmpty())
                entry = at->property("entryKey").toString();
        }
        if (entry == focusEntry && fact == focusFact) {
            target = candidate;
            break;
        }
    }
    // What had it left the list: the first one that is still there, or the page.
    if (target == nullptr)
        target = content->findChild<FactButton*>();
    (target != nullptr ? target : scroll_)->setFocus(Qt::OtherFocusReason);
}

void Page::buildControls(QVBoxLayout* column, const QList<Entry>& entries) {
    auto* body = column->parentWidget();
    auto* row = new QWidget(body);
    row->setObjectName(QStringLiteral("attentionFilters"));
    auto* flow = new team_page::Flow(row, px(8), px(8));
    QStringList names{tr("All")};
    for (const Group group : groups)
        names.append(groupTitle(group));
    if (roomy_) {
        auto* segments = new faifo::SegmentedControl(names, row);
        segments->setObjectName(QStringLiteral("attentionGroups"));
        segments->setAccessibleName(tr("Group"));
        segments->setCurrentIndex(filter_.group ? static_cast<int>(*filter_.group) + 1 : 0);
        connect(segments, &faifo::SegmentedControl::activated, this, [this](const int index) {
            filter_.group = index > 0 ? std::optional(groups.at(index - 1)) : std::nullopt;
            scheduleRebuild();
        });
        flow->addWidget(segments);
    } else {
        auto* select = new faifo::Select(row);
        select->setObjectName(QStringLiteral("attentionGroupSelect"));
        select->setAccessibleName(tr("Group"));
        select->addItems(names);
        select->setItemText(0, tr("All groups"));
        select->setCurrentIndex(filter_.group ? static_cast<int>(*filter_.group) + 1 : 0);
        connect(select, &QComboBox::activated, this, [this](const int index) {
            filter_.group = index > 0 ? std::optional(groups.at(index - 1)) : std::nullopt;
            scheduleRebuild();
        });
        flow->addWidget(select);
    }

    const QList<Board::Machine> machines = board_.machines();
    // The repositories that have something, of the chosen machine; the machine's name tells two
    // of one name apart.
    QList<std::pair<QString, Entry>> repositories;
    for (const Entry& entry : entries) {
        if (!filter_.machineId.isEmpty() && entry.machineId != filter_.machineId)
            continue;
        const QString key = repositoryKey(entry);
        if (std::none_of(repositories.cbegin(), repositories.cend(),
                         [&key](const auto& known) { return known.first == key; }))
            repositories.append({key, entry});
    }
    std::sort(repositories.begin(), repositories.end(), [](const auto& a, const auto& b) {
        const int names = a.second.repositoryName.localeAwareCompare(b.second.repositoryName);
        return names != 0 ? names < 0 : a.first < b.first;
    });
    auto* repository = new faifo::Select(row);
    repository->setObjectName(QStringLiteral("attentionRepositories"));
    repository->setAccessibleName(tr("Repository"));
    repository->setFixedWidth(px(200));
    repository->addItem(tr("All repositories"));
    const QString chosen = filter_.machineId + u'\n' + filter_.repository;
    bool listed = filter_.repository.isEmpty();
    for (const auto& [key, entry] : std::as_const(repositories)) {
        const bool ambiguous =
            std::count_if(repositories.cbegin(), repositories.cend(), [&entry](const auto& other) {
                return other.second.repositoryName == entry.repositoryName;
            }) > 1;
        repository->addItem(
            ambiguous ? QStringLiteral("%1 · %2").arg(entry.repositoryName, entry.machineName)
                      : entry.repositoryName,
            key);
        repository->setItemData(repository->count() - 1, entry.repository, Qt::ToolTipRole);
        if (key == chosen) {
            repository->setCurrentIndex(repository->count() - 1);
            listed = true;
        }
    }
    // The chosen repository stays named while nothing waits in it.
    if (!listed) {
        repository->addItem(filter_.repository.section(u'/', -1), chosen);
        repository->setCurrentIndex(repository->count() - 1);
    }
    connect(repository, &QComboBox::activated, this, [this, repository](const int index) {
        const QString key = repository->itemData(index).toString();
        filter_.repository = key.section(u'\n', 1);
        if (!filter_.repository.isEmpty())
            filter_.machineId = key.section(u'\n', 0, 0);
        scheduleRebuild();
    });
    flow->addWidget(repository);

    auto* machine = new faifo::Select(row);
    machine->setObjectName(QStringLiteral("attentionMachines"));
    machine->setAccessibleName(tr("Machine"));
    machine->setFixedWidth(px(200));
    machine->addItem(tr("All machines"));
    for (const Board::Machine& known : machines) {
        machine->addItem(known.online ? known.name : tr("%1 (offline)").arg(known.name), known.id);
        if (known.id == filter_.machineId)
            machine->setCurrentIndex(machine->count() - 1);
    }
    connect(machine, &QComboBox::activated, this, [this, machine](const int index) {
        const QString id = machine->itemData(index).toString();
        if (id == filter_.machineId)
            return;
        filter_.machineId = id;
        filter_.repository.clear();
        scheduleRebuild();
    });
    flow->addWidget(machine);
    column->addWidget(row);
}

void Page::buildOffline(QVBoxLayout* column) {
    for (const Board::Machine& machine : board_.machines()) {
        if (machine.online || (!filter_.machineId.isEmpty() && machine.id != filter_.machineId))
            continue;
        const QString when = whenText(machine.verifiedAt.toMSecsSinceEpoch());
        auto* banner = new faifo::Banner(
            faifo::BannerTone::Warning, tr("%1 is offline").arg(machine.name),
            tr("What it lists here was last read at %1. It is read again once connected.")
                .arg(when),
            column->parentWidget());
        banner->setObjectName(QStringLiteral("attentionOffline"));
        // This Mac's engine connects again by itself; another machine's route is in Connections.
        if (machine.id != Board::kLocalMachine) {
            auto* connections = banner->setAction(tr("Open Connections"));
            connections->setObjectName(QStringLiteral("attentionConnections"));
            connect(connections, &QAbstractButton::clicked, this, &Page::connectionsRequested);
        }
        column->addWidget(banner);
    }
}

void Page::buildGroups(QVBoxLayout* column, const QList<Entry>& entries) {
    auto* body = column->parentWidget();
    for (const Group group : groups) {
        QList<Entry> members;
        std::copy_if(entries.cbegin(), entries.cend(), std::back_inserter(members),
                     [group](const Entry& entry) { return entry.group() == group; });
        if (members.isEmpty())
            continue;
        auto* section = new QVBoxLayout;
        section->setSpacing(px(8));
        auto* line = new QHBoxLayout;
        line->setSpacing(px(8));
        auto* title = new Text(groupTitle(group), body, Text::Fit::Elide);
        title->setObjectName(QStringLiteral("attentionGroupTitle"));
        title->setType(15, QFont::DemiBold);
        line->addWidget(title);
        line->addWidget(
            new faifo::Badge(QString::number(members.size()), faifo::BadgeTone::Neutral, body));
        line->addStretch();
        section->addLayout(line);
        auto* panel = new team_page::Panel(body);
        panel->setObjectName(QStringLiteral("attentionGroup"));
        panel->setProperty("group", static_cast<int>(group));
        auto* rows = new QVBoxLayout(panel);
        rows->setContentsMargins(px(1), 0, px(1), px(4));
        rows->setSpacing(0);
        for (qsizetype index = 0; index < members.size(); ++index) {
            const Entry& entry = members.at(index);
            auto* row = new EntryRow(entry, board_.isOnline(entry.machineId), index > 0, panel);
            connect(row, &EntryRow::opened, this, &Page::openRequested);
            connect(row, &EntryRow::dismissed, this,
                    [this](const QString& key, const QString& fact) { board_.dismiss(key, fact); });
            rows->addWidget(row);
        }
        section->addWidget(panel);
        column->addLayout(section);
    }
}

void Page::buildEmpty(QVBoxLayout* column, const bool filtered) {
    auto* empty = new faifo::EmptyState(
        QStringLiteral("check"),
        filtered ? tr("Nothing here with these filters") : tr("Nothing waits for you"),
        filtered ? tr("Other repositories, machines or groups still have entries.")
                 : tr("Questions, failures and finished work will show up here."),
        column->parentWidget());
    empty->setObjectName(QStringLiteral("attentionEmpty"));
    if (filtered) {
        auto* clear = empty->setAction(tr("Clear filters"));
        clear->setObjectName(QStringLiteral("attentionClearFilters"));
        connect(clear, &QAbstractButton::clicked, this, [this] {
            filter_ = {};
            scheduleRebuild();
        });
    }
    column->addSpacing(px(24));
    column->addWidget(empty);
}

} // namespace faifocode::attention
