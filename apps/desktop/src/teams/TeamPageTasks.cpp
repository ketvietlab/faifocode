#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoIcons.h"
#include "FaifoSegmentedControl.h"
#include "FaifoSelect.h"
#include "FaifoTokens.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMenus.h"
#include "teams/TeamPage.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamTaskDialog.h"
#include "teams/TeamTaskForms.h"
#include "teams/TeamTaskSteps.h"

#include <algorithm>
#include <memory>

#include <QHBoxLayout>
#include <QHeaderView>
#include <QScrollArea>
#include <QTableWidget>
#include <QVBoxLayout>

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;

faifo::BadgeTone stateTone(const QString& state) {
    if (state == QStringLiteral("in_progress"))
        return faifo::BadgeTone::Accent;
    if (state == QStringLiteral("in_review"))
        return faifo::BadgeTone::Info;
    if (state == QStringLiteral("blocked"))
        return faifo::BadgeTone::Warning;
    if (state == QStringLiteral("ready") || state == QStringLiteral("done"))
        return faifo::BadgeTone::Success;
    return faifo::BadgeTone::Neutral;
}

QString hex(const QStringView token) {
    return faifo::Tokens::color(token, faifo::Appearance::instance().theme()).name(QColor::HexArgb);
}

// The state as the kit's badge, over the cell whose text the delegate leaves out.
QWidget* stateCell(const QString& state, QWidget* parent) {
    auto* cell = new QWidget(parent);
    cell->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto* line = new QHBoxLayout(cell);
    line->setContentsMargins(px(8), 0, px(8), 0);
    line->setSpacing(px(6));
    line->addWidget(new faifo::Badge(team_states::label(state), stateTone(state), cell));
    line->addStretch();
    return cell;
}

// Room for every state, shown now or not: a task that changes state moves no column.
int stateColumnWidth(QWidget* parent) {
    int width = px(96);
    for (const QString& state : team_states::all()) {
        const std::unique_ptr<QWidget> cell(stateCell(state, parent));
        width = qMax(width, cell->sizeHint().width());
    }
    return width;
}

// Porto Faifo draws proportional figures: with even ones a count keeps its width as it changes.
void useTabularFigures(QWidget* widget) {
    QFont figures;
    figures.setFeature(QFont::Tag("tnum"), 1);
    widget->setFont(figures);
}

} // namespace

bool TeamPage::inPlanFilter(const QJsonObject& task) const {
    if (!planFilter_.active())
        return true;
    if (planFilter_.legacyId.isEmpty())
        return task.value(QStringLiteral("planning_round")).toInteger() == planFilter_.round;
    return task.value(QStringLiteral("planning_round_id")).toString() == planFilter_.legacyId &&
           task.value(QStringLiteral("planning_revision")).toInteger() ==
               planFilter_.legacyRevision;
}

void TeamPage::showPlanRound(const qint64 round, const QString& legacyId,
                             const qint64 legacyRevision) {
    planFilter_ = {round, legacyId, legacyRevision};
    rebuildSections({Section::Tasks});
    if (auto* section = sections_.at(static_cast<int>(Section::Tasks)))
        scroll_->ensureWidgetVisible(section, 0, 0);
    if (auto* chip = column_->findChild<QWidget*>(QStringLiteral("teamTaskPlanFilterClear")))
        chip->setFocus(Qt::OtherFocusReason);
}

void TeamPage::setPlanFilter(const PlanFilter& filter) {
    planFilter_ = filter;
    rebuildSections({Section::Tasks});
}

void TeamPage::clearPlanRound() { setPlanFilter({}); }

// Says the board shows one planning round, and takes that filter off.
void TeamPage::addPlanFilterChip() {
    if (!planFilter_.active())
        return;
    auto* chip = new faifo::Button(
        planFilter_.round > 0 ? tr("From Round %1").arg(planFilter_.round) : tr("From this plan"),
        faifo::ButtonVariant::Secondary, column_);
    chip->setObjectName(QStringLiteral("teamTaskPlanFilterClear"));
    chip->setControlSize(faifo::ControlSize::Small);
    chip->setIcon(faifo::Icons::icon(u"close"));
    chip->setAccessibleName(tr("Clear the plan filter"));
    chip->setToolTip(tr("Show the tasks of every round"));
    connect(chip, &QAbstractButton::clicked, this, &TeamPage::clearPlanRound, Qt::QueuedConnection);
    layout_->addWidget(chip, 0, Qt::AlignLeft);
    const bool current =
        planFilter_.legacyId.isEmpty() &&
        planningView_.value(QStringLiteral("round")).toInteger() == planFilter_.round;
    const auto archived = planningView_.value(QStringLiteral("tasks"))
                              .toObject()
                              .value(QStringLiteral("archived"))
                              .toInteger();
    if (current && archived > 0) {
        auto* note =
            new Text(archived == 1 ? tr("1 task of this round was archived.")
                                   : tr("%1 tasks of this round were archived.").arg(archived),
                     column_);
        note->setObjectName(QStringLiteral("teamTaskPlanArchived"));
        note->setType(12);
        note->setTone(QStringLiteral("text-muted"));
        layout_->addWidget(note);
    }
}

void TeamPage::buildTasks(const QJsonObject& team) {
    const QJsonArray all = team.value(QStringLiteral("tasks")).toArray();
    // The counts are of what the board can show: one planning round, or all of them.
    QJsonArray tasks;
    for (const auto& value : all)
        if (inPlanFilter(value.toObject()))
            tasks.append(value);
    const auto counted = [&tasks](const QString& state) {
        return std::count_if(tasks.begin(), tasks.end(), [&state](const auto& value) {
            return value.toObject().value(QStringLiteral("state")).toString() == state;
        });
    };
    QStringList labels{tr("All %1").arg(tasks.size())};
    for (const QString& state : team_states::all())
        labels.append(QStringLiteral("%1 %2").arg(team_states::label(state)).arg(counted(state)));
    const int current = filter_.isEmpty() ? 0 : team_states::all().indexOf(filter_) + 1;
    const auto choose = [this](const int index) {
        filter_ = index <= 0 ? QString{} : team_states::all().value(index - 1);
        fillTasks();
    };
    // Segments beside the title while they fit; the same choices as a select when they do not.
    // Both are made inside the column: a widget without a parent that is shown becomes a
    // window of its own for a moment (T-6, finding A3).
    QWidget* filter = nullptr;
    auto* segments = new faifo::SegmentedControl(labels, column_);
    useTabularFigures(segments);
    segmentedWidth_ = segments->sizeHint().width();
    segmented_ = filterFits();
    if (segmented_) {
        segments->setCurrentIndex(current);
        connect(segments, &faifo::SegmentedControl::currentChanged, this, choose);
        filter = segments;
    } else {
        delete segments;
        auto* select = new faifo::Select(column_);
        useTabularFigures(select);
        select->addItems(labels);
        select->setCurrentIndex(current);
        connect(select, &QComboBox::activated, this, choose);
        filter = select;
    }
    filter->setObjectName(QStringLiteral("teamTaskFilter"));
    filter->setAccessibleName(tr("Show tasks"));
    filter->setVisible(!tasks.isEmpty());
    // ADR 2026-12-09, as mockups/qt's board: a team whose tasks carry steps plans epics, and
    // the board counts their steps instead of their criteria.
    const bool epics = std::any_of(tasks.begin(), tasks.end(), [](const QJsonValue& value) {
        return TeamTaskSteps::hasSteps(value.toObject());
    });
    addSection(epics ? tr("Epics") : tr("Tasks"),
               tasks.isEmpty()
                   ? QString{}
                   : tr("%1 of %2 done").arg(counted(QStringLiteral("done"))).arg(tasks.size()),
               "teamTasksHeading", filter);
    addPlanFilterChip();

    auto* panel = new team_page::Panel(column_);
    panel->setObjectName(QStringLiteral("teamTasksPanel"));
    auto* box = new QVBoxLayout(panel);
    box->setContentsMargins(1, 1, 1, 1);
    box->setSpacing(0);
    tasks_ = new QTableWidget(panel);
    tasks_->setObjectName(QStringLiteral("teamTasksTable"));
    tasks_->setAccessibleName(epics ? tr("Epics") : tr("Tasks"));
    tasks_->setColumnCount(7);
    tasks_->setHorizontalHeaderLabels({epics ? tr("Epic") : tr("Task"), tr("Title"),
                                       epics ? tr("Steps") : tr("Criteria"), tr("Owner"),
                                       tr("Lane"), tr("State"), tr("PR")});
    tasks_->setFrameShape(QFrame::NoFrame);
    tasks_->setShowGrid(false);
    tasks_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    tasks_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    tasks_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tasks_->setSelectionBehavior(QAbstractItemView::SelectRows);
    tasks_->setSelectionMode(QAbstractItemView::SingleSelection);
    tasks_->setTabKeyNavigation(false);
    tasks_->verticalHeader()->hide();
    // An epic's row has room for its current step under the title.
    tasks_->verticalHeader()->setDefaultSectionSize(px(epics ? 60 : 48));
    QHeaderView* header = tasks_->horizontalHeader();
    header->setMinimumSectionSize(px(40));
    header->setSectionResizeMode(QHeaderView::Fixed);
    header->setSectionResizeMode(1, QHeaderView::Stretch);
    header->setHighlightSections(false);
    header->setSectionsClickable(false);
    header->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    header->setFixedHeight(px(34));
    tasks_->setColumnWidth(0, px(72));
    tasks_->setColumnWidth(2, px(72));
    tasks_->setColumnWidth(3, px(140));
    tasks_->setColumnWidth(4, px(140));
    tasks_->setColumnWidth(6, px(96));
    tasks_->setStyleSheet(
        QStringLiteral(
            "QTableWidget { background: transparent; border: none; }"
            "QHeaderView { background: transparent; border: none; }"
            "QHeaderView::section { background: transparent; border: none;"
            " border-bottom: 1px solid %1; color: %2; font-size: %3px; padding: 0 0 0 %4px; }"
            "QHeaderView::section:first { padding-left: %5px; }")
            .arg(hex(u"panel-border"), hex(u"text-muted"))
            .arg(px(12))
            .arg(px(8))
            .arg(px(18)));
    tasks_->setProperty("team", team);
    tasks_->setProperty("epics", epics);
    taskRows_ = new team_page::TaskRows(tasks_);
    connect(taskRows_, &team_page::TaskRows::chosen, this,
            [this](const int row) { openTask(tasks_->item(row, 0)->text()); });
    box->addWidget(tasks_);
    taskHint_ = new Text({}, panel);
    taskHint_->setObjectName(QStringLiteral("teamTasksEmpty"));
    taskHint_->setTone(QStringLiteral("text-secondary"));
    taskHint_->setContentsMargins(px(18), px(14), px(18), px(16));
    box->addWidget(taskHint_);
    fillTasks();
    layout_->addWidget(panel);
    // The user adds a task of their own under the list.
    auto* create = new faifo::Button(tr("New task…"), faifo::ButtonVariant::Ghost, column_);
    create->setObjectName(QStringLiteral("teamTaskCreateOpen"));
    create->setControlSize(faifo::ControlSize::Small);
    connect(create, &QAbstractButton::clicked, this,
            [this] { TeamTaskForms::openCreate(this, teams_, teamId_); });
    layout_->addWidget(create, 0, Qt::AlignLeft);
}

void TeamPage::fillTasks() {
    if (tasks_ == nullptr)
        return;
    const QJsonObject team = tasks_->property("team").toJsonObject();
    const QJsonArray all = team.value(QStringLiteral("tasks")).toArray();
    const bool epics = tasks_->property("epics").toBool();
    QList<QJsonObject> shown;
    for (const auto& value : all)
        if (inPlanFilter(value.toObject()) &&
            (filter_.isEmpty() ||
             value.toObject().value(QStringLiteral("state")).toString() == filter_))
            shown.append(value.toObject());
    tasks_->setRowCount(0); // also drops the badges of the rows before
    tasks_->setRowCount(static_cast<int>(shown.size()));
    int stateWidth = stateColumnWidth(tasks_);
    for (int row = 0; row < shown.size(); ++row) {
        const QJsonObject& task = shown.at(row);
        const int criteria =
            static_cast<int>(task.value(QStringLiteral("criteria")).toArray().size());
        const QString stateId = task.value(QStringLiteral("state")).toString();
        const QString state = team_states::label(stateId);
        const QString pullRequest = task.value(QStringLiteral("pull_request")).toString();
        // ADR 2026-12-09: the step in progress shows under the title (TaskRows::kStepRole).
        const QString now = TeamTaskSteps::currentStepText(task);
        const QString title = task.value(QStringLiteral("title")).toString();
        const int steps = static_cast<int>(task.value(QStringLiteral("steps")).toArray().size());
        QString count = QStringLiteral("—");
        if (epics && steps > 0)
            count = QStringLiteral("%1/%2").arg(TeamTaskSteps::stepsDone(task)).arg(steps);
        else if (!epics && criteria > 0)
            count = QStringLiteral("%1/%2")
                        .arg(task.value(QStringLiteral("criteria_met")).toInt())
                        .arg(criteria);
        const QStringList cells{task.value(QStringLiteral("id")).toString(),
                                title,
                                count,
                                memberName(team, task.value(QStringLiteral("owner")).toString()),
                                task.value(QStringLiteral("lane")).toString(),
                                state,
                                pullRequest.isEmpty() ? QStringLiteral("—") : pullRequest};
        for (int column = 0; column < cells.size(); ++column) {
            auto* item = new QTableWidgetItem(cells.at(column));
            // A cell elides; its whole value stays one hover away.
            item->setToolTip(cells.at(column));
            if (column == 1 && !now.isEmpty()) {
                item->setData(team_page::TaskRows::kStepRole, now);
                item->setToolTip(QStringLiteral("%1\n%2").arg(title, now));
            }
            tasks_->setItem(row, column, item);
        }
        // Only a state this version does not know can still need more room.
        QWidget* cell = stateCell(stateId, tasks_);
        stateWidth = qMax(stateWidth, cell->sizeHint().width());
        tasks_->setCellWidget(row, team_page::TaskRows::kStateColumn, cell);
    }
    tasks_->setColumnWidth(team_page::TaskRows::kStateColumn, stateWidth);
    tasks_->setFixedHeight(tasks_->horizontalHeader()->height() +
                           tasks_->rowCount() * tasks_->verticalHeader()->defaultSectionSize());
    const auto state = team_states::label(filter_).toLower();
    taskHint_->setText(
        all.isEmpty() ? tr("No task yet. The leader breaks the goal into tasks, writes what done "
                           "means for each, then assigns them.")
        : !planFilter_.active() ? tr("No task is %1.").arg(state)
        : filter_.isEmpty()     ? tr("No task of this round is on the board.")
                                : tr("No task of this round is %1.").arg(state));
    taskHint_->setVisible(shown.isEmpty());
    taskRows_->fit();
}

void TeamPage::setTaskFilter(const QString& state) {
    filter_ = state;
    const int index = state.isEmpty() ? 0 : team_states::all().indexOf(state) + 1;
    if (auto* segments = column_->findChild<faifo::SegmentedControl*>("teamTaskFilter"))
        segments->setCurrentIndex(index);
    if (auto* select = column_->findChild<faifo::Select*>("teamTaskFilter"))
        select->setCurrentIndex(index);
    fillTasks();
}

faifo::Dialog* TeamPage::openTask(const QString& taskId) {
    auto* dialog = TeamTaskDialog::present(this, teams_, teamId_, taskId);
    if (auto* body = dialog->findChild<TeamTaskDialog*>())
        connect(body, &TeamTaskDialog::ownerRequested, this, &TeamPage::conversationRequested);
    return dialog;
}

} // namespace faifocode
