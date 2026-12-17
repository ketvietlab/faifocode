// ADR 2026-12-09: the steps of a task. A step owns a contiguous run of the task's criteria;
// its state is derived from them and from the task's state, never stored.
#pragma once

#include "teams/Team.h"
#include "teams/TeamRules.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>

#include <optional>

namespace faifocode::daemon::teams::steps {

// One step of a new task, or one added to a task.
struct Draft final {
    QString title;
    QString kind;
    QStringList criteria;
};

// A draft from a request: {title, kind, criteria}; and a list of them.
[[nodiscard]] Draft draftFromJson(const QJsonObject& json);
[[nodiscard]] QList<Draft> draftsFromJson(const QJsonValue& value);

// Refuses drafts a task holding `criteria` criteria in `steps` steps cannot take: a step
// without a title or criteria, an unknown kind, too many steps or criteria, a text too long.
[[nodiscard]] std::optional<TeamError> check(const QList<Draft>& drafts, qsizetype criteria,
                                             qsizetype steps);

// A step is done when it has criteria and all of them are met, or when its task is Ready
// or Done.
[[nodiscard]] bool done(const Task& task, int step);
// The first step not done while the task is In progress or Blocked; -1 otherwise.
[[nodiscard]] int current(const Task& task);
// The criteria of `step`, met and in all.
[[nodiscard]] int metCount(const Task& task, int step);
[[nodiscard]] int criteriaCount(const Task& task, int step);
[[nodiscard]] bool validKind(const QString& kind);

// Gives a task without steps one step, titled after the task, holding its criteria.
void ensure(Task& task);
// Appends a step with its criteria (and their marks) at the end of the task.
void append(Task& task, const Step& step, const QList<Criterion>& criteria);
// Removes `step` and its criteria; the criteria of the steps after it move down by one.
void remove(Task& task, int step);
// Appends a criterion to the task's last step (or to the task, when it has no steps).
void appendCriterion(Task& task, const QString& text, bool met = false);
// Replaces the texts of the criteria. An unchanged text keeps its mark and its step; a new
// one joins the step of the criterion before it (the first step when it comes first).
void replaceCriteria(Task& task, const QStringList& texts);
// Makes a document read from the journal hold together: no step data without steps, every
// criterion in a step that exists and in step order.
void normalize(Task& task);

// The criteria as an agent reads them, numbered from 1 across the task: under a heading per
// step ("Step 2 of 3 (follow-up): title", "now" on the current one) when the task has steps.
// `marks` adds "[x]" or "[ ]" before each.
[[nodiscard]] QStringList briefLines(const Task& task, bool marks);

// The steps of the team document: [{title, kind, origin?}].
[[nodiscard]] QJsonArray toJson(const Task& task);
[[nodiscard]] QList<Step> fromJson(const QJsonValue& value);

} // namespace faifocode::daemon::teams::steps
