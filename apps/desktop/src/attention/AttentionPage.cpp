// SPDX-License-Identifier: MPL-2.0
#include "attention/AttentionPage.h"

#include "FaifoAppearance.h"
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
    connect(&board_, &Board::changed, this, [this] {
        noteMachine();
        scheduleRebuild();
    });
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
    seenMachine_.clear();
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

Page::Focus Page::focused() const {
    Focus focus;
    const QWidget* widget = focusWidget();
    if (widget == nullptr || widget == scroll_ || !widget->hasFocus())
        return focus;
    focus.name = widget->objectName();
    for (const QWidget* at = widget; at != nullptr && at != this; at = at->parentWidget()) {
        if (focus.reply.isEmpty())
            focus.reply = at->property("replyId").toString();
        if (focus.fact.isEmpty())
            focus.fact = at->property("factId").toString();
        if (focus.entry.isEmpty())
            focus.entry = at->property("entryKey").toString();
    }
    return focus;
}

void Page::restoreFocus(const Focus& focus, QWidget* content) {
    if (focus.name.isEmpty())
        return;
    for (QWidget* candidate : content->findChildren<QWidget*>(focus.name)) {
        Focus at;
        for (const QWidget* up = candidate; up != nullptr && up != content;
             up = up->parentWidget()) {
            if (at.reply.isEmpty())
                at.reply = up->property("replyId").toString();
            if (at.fact.isEmpty())
                at.fact = up->property("factId").toString();
            if (at.entry.isEmpty())
                at.entry = up->property("entryKey").toString();
        }
        if (at.entry == focus.entry && at.fact == focus.fact && at.reply == focus.reply &&
            candidate->isEnabled()) {
            candidate->setFocus(Qt::OtherFocusReason);
            return;
        }
    }
    // What had it left the list: the same card or row, else the first one, else the page.
    QWidget* target = nullptr;
    for (auto* button : content->findChildren<QAbstractButton*>()) {
        if (!button->isEnabled() || button->focusPolicy() == Qt::NoFocus)
            continue;
        QString entry;
        for (const QWidget* up = button; up != nullptr && up != content; up = up->parentWidget())
            if (entry.isEmpty())
                entry = up->property("entryKey").toString();
        if (entry.isEmpty())
            continue;
        if (target == nullptr)
            target = button;
        if (entry == focus.entry) {
            target = button;
            break;
        }
    }
    (target != nullptr ? target : static_cast<QWidget*>(scroll_))->setFocus(Qt::OtherFocusReason);
}

bool Page::noteMachine() {
    const QList<Board::Machine> machines = board_.machines();
    const bool listed =
        std::any_of(machines.cbegin(), machines.cend(),
                    [this](const Board::Machine& known) { return known.id == filter_.machineId; });
    if (listed)
        seenMachine_ = filter_.machineId;
    return listed;
}

void Page::rebuild() {
    rebuildPending_ = false;
    roomy_ = roomy();
    const int position = scroll_->verticalScrollBar()->value();
    const Focus focus = focusNext_ ? *std::exchange(focusNext_, std::nullopt) : focused();
    const QList<Entry> all = board_.entries();
    reconcile(all);
    // A machine that left takes its filters along: its chooser may be gone with it. One that
    // has not reported yet keeps them, and the page waits for it.
    const QList<Board::Machine> machines = board_.machines();
    const bool listed =
        std::any_of(machines.cbegin(), machines.cend(),
                    [this](const Board::Machine& known) { return known.id == filter_.machineId; });
    if (listed) {
        seenMachine_ = filter_.machineId;
    } else if (!filter_.machineId.isEmpty() && filter_.machineId == seenMachine_) {
        filter_.machineId.clear();
        filter_.repository.clear();
    }
    const bool awaited = !filter_.machineId.isEmpty() && !listed;

    QList<Members> replies;
    QList<Members> reviews;
    QList<Members> results;
    int cards = 0;
    int waiting = 0;
    for (const Entry& entry : all) {
        Members reply{entry, {}};
        Members review{entry, {}};
        Members result{entry, {}};
        for (const Fact& fact : entry.facts) {
            const Group group = groupOf(fact.kind);
            if (group == Group::NeedsReview)
                review.facts.append(fact);
            else if (group == Group::Results)
                result.facts.append(fact);
            else if (!isFinished(entry, fact))
                reply.facts.append(fact);
        }
        waiting += reply.facts.isEmpty() ? 0 : 1;
        if ((!filter_.machineId.isEmpty() && entry.machineId != filter_.machineId) ||
            (!filter_.repository.isEmpty() && entry.repository != filter_.repository))
            continue;
        if (!reply.facts.isEmpty()) {
            cards += static_cast<int>(reply.facts.size());
            replies.append(reply);
        }
        if (!review.facts.isEmpty())
            reviews.append(review);
        if (!result.facts.isEmpty())
            results.append(result);
    }

    auto* content = new QWidget;
    content->setObjectName(QStringLiteral("attentionContent"));
    auto* centred = new QHBoxLayout(content);
    const int side = px(roomy_ ? 28 : 14);
    centred->setContentsMargins(side, px(roomy_ ? 28 : 18), side, px(32));
    auto* body = new QWidget(content);
    body->setObjectName(QStringLiteral("attentionColumn"));
    body->setMaximumWidth(px(columnWidth));
    centred->addWidget(body);
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(px(20));

    auto* heading = new QVBoxLayout;
    heading->setSpacing(px(4));
    auto* title = new Text(tr("Attention"), body);
    title->setObjectName(QStringLiteral("attentionTitle"));
    title->setType(18, QFont::DemiBold);
    heading->addWidget(title);
    auto* about =
        new Text(waiting == 0   ? tr("No conversation waits for your reply.")
                 : waiting == 1 ? tr("1 conversation waits for your reply.")
                                : tr("%1 conversations wait for your reply.").arg(waiting),
                 body);
    about->setObjectName(QStringLiteral("attentionSummary"));
    about->setTone(QStringLiteral("text-secondary"));
    heading->addWidget(about);
    column->addLayout(heading);

    const bool nothing = all.isEmpty() && finished_.isEmpty();
    if (!nothing && !awaited)
        buildControls(column, all, cards, static_cast<int>(reviews.size()),
                      static_cast<int>(results.size()));
    buildOffline(column);
    const auto shows = [this](const Group group) {
        return !filter_.group || *filter_.group == group;
    };
    const bool anyReply = shows(Group::NeedsReply) && (!replies.isEmpty() || !finished_.isEmpty());
    const bool anyReview = shows(Group::NeedsReview) && !reviews.isEmpty();
    const bool anyResult = shows(Group::Results) && !results.isEmpty();
    if (awaited) {
        buildAwaited(column);
    } else {
        if (anyReply)
            buildReplies(column, replies, cards);
        if (anyReview)
            buildReviews(column, reviews);
        if (anyResult)
            buildResults(column, results);
        if (!anyReply && !anyReview && !anyResult)
            buildEmpty(column, nothing,
                       replies.isEmpty() && reviews.isEmpty() && results.isEmpty() &&
                           !all.isEmpty());
    }
    column->addStretch();

    scroll_->setWidget(content); // deletes the previous content
    content->adjustSize();
    scroll_->verticalScrollBar()->setValue(position);
    restoreFocus(focus, content);
}

void Page::buildControls(QVBoxLayout* column, const QList<Entry>& entries, const int replies,
                         const int reviews, const int results) {
    auto* body = column->parentWidget();
    auto* row = new QWidget(body);
    row->setObjectName(QStringLiteral("attentionFilters"));
    auto* flow = new team_page::Flow(row, px(8), px(8));
    const std::array names{tr("All"), tr("Needs reply"), tr("Needs review"), tr("Unread results")};
    const std::array counts{0, replies, reviews, results};
    const int current = filter_.group ? static_cast<int>(*filter_.group) + 1 : 0;
    const auto choose = [this](const int index) {
        filter_.group = index > 0 ? std::optional(groups.at(index - 1)) : std::nullopt;
        scheduleRebuild();
    };
    if (roomy_) {
        QStringList labels;
        for (size_t index = 0; index < names.size(); ++index)
            labels.append(counts[index] > 0
                              ? QStringLiteral("%1  %2").arg(names[index]).arg(counts[index])
                              : names[index]);
        auto* segments = new faifo::SegmentedControl(labels, row);
        segments->setObjectName(QStringLiteral("attentionGroups"));
        segments->setAccessibleName(tr("Group"));
        segments->setCurrentIndex(current);
        connect(segments, &faifo::SegmentedControl::activated, this, choose);
        flow->addWidget(segments);
    } else {
        auto* select = new faifo::Select(row);
        select->setObjectName(QStringLiteral("attentionGroupSelect"));
        select->setAccessibleName(tr("Group"));
        for (size_t index = 0; index < names.size(); ++index) {
            const QString name = index == 0 ? tr("All groups") : names[index];
            select->addItem(
                counts[index] > 0 ? QStringLiteral("%1 (%2)").arg(name).arg(counts[index]) : name);
        }
        select->setCurrentIndex(current);
        connect(select, &QComboBox::activated, this, choose);
        flow->addWidget(select);
    }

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
        const int order = a.second.repositoryName.localeAwareCompare(b.second.repositoryName);
        return order != 0 ? order < 0 : a.first < b.first;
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

    const QList<Board::Machine> machines = board_.machines();
    if (machines.size() > 1) {
        auto* machine = new faifo::Select(row);
        machine->setObjectName(QStringLiteral("attentionMachines"));
        machine->setAccessibleName(tr("Machine"));
        machine->setFixedWidth(px(200));
        machine->addItem(tr("All machines"));
        for (const Board::Machine& known : machines) {
            machine->addItem(known.online ? known.name : tr("%1 (offline)").arg(known.name),
                             known.id);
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
    }
    column->addWidget(row);
}

void Page::buildOffline(QVBoxLayout* column) {
    for (const Board::Machine& machine : board_.machines()) {
        if (machine.online || (!filter_.machineId.isEmpty() && machine.id != filter_.machineId))
            continue;
        auto* banner =
            new faifo::Banner(faifo::BannerTone::Warning, tr("%1 is offline").arg(machine.name),
                              tr("Last read at %1. You can answer again once it is connected.")
                                  .arg(whenText(machine.verifiedAt.toMSecsSinceEpoch())),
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

void Page::buildEmpty(QVBoxLayout* column, const bool nothing, const bool filtered) {
    const QString title = filtered  ? tr("Nothing here with these filters")
                          : nothing ? tr("Nothing waits for you")
                                    : tr("Nothing here");
    const QString message = filtered ? tr("Other repositories or machines still have entries.")
                            : nothing
                                ? tr("Questions, reviews and finished work will show up here.")
                                : tr("Other groups still have entries.");
    auto* empty =
        new faifo::EmptyState(QStringLiteral("check"), title, message, column->parentWidget());
    empty->setObjectName(QStringLiteral("attentionEmpty"));
    if (filtered)
        addClearFilters(empty);
    column->addSpacing(px(24));
    column->addWidget(empty);
}

void Page::buildAwaited(QVBoxLayout* column) {
    auto* empty = new faifo::EmptyState(QStringLiteral("check"), tr("Waiting for this machine"),
                                        tr("Its entries show here once it is connected."),
                                        column->parentWidget());
    empty->setObjectName(QStringLiteral("attentionAwaited"));
    addClearFilters(empty);
    column->addSpacing(px(24));
    column->addWidget(empty);
}

void Page::addClearFilters(faifo::EmptyState* empty) {
    auto* clear = empty->setAction(tr("Clear filters"));
    clear->setObjectName(QStringLiteral("attentionClearFilters"));
    connect(clear, &QAbstractButton::clicked, this, [this] {
        filter_ = {};
        scheduleRebuild();
    });
}

} // namespace faifocode::attention
