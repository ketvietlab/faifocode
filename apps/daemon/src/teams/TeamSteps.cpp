#include "teams/TeamSteps.h"

#include <QJsonObject>

#include <algorithm>

namespace faifocode::daemon::teams::steps {
namespace {

TeamError invalid(const QString& message) { return {QStringLiteral("invalid_payload"), message}; }

} // namespace

Draft draftFromJson(const QJsonObject& json) {
    Draft draft{.title = json.value(QStringLiteral("title")).toString(),
                .kind = json.value(QStringLiteral("kind")).toString()};
    for (const QJsonValue& value : json.value(QStringLiteral("criteria")).toArray())
        draft.criteria.append(value.toString());
    return draft;
}

QList<Draft> draftsFromJson(const QJsonValue& value) {
    QList<Draft> drafts;
    for (const QJsonValue& entry : value.toArray())
        drafts.append(draftFromJson(entry.toObject()));
    return drafts;
}

std::optional<TeamError> check(const QList<Draft>& drafts, qsizetype criteria, qsizetype steps) {
    if (steps + drafts.size() > maximumSteps)
        return invalid(QStringLiteral("A task has at most %1 steps.").arg(maximumSteps));
    for (const Draft& draft : drafts) {
        if (draft.title.trimmed().isEmpty())
            return invalid(QStringLiteral("A step has no title."));
        if (draft.title.toUtf8().size() > 300)
            return invalid(QStringLiteral("A step's title is longer than 300 bytes."));
        if (!validKind(draft.kind))
            return invalid(QStringLiteral("A step's kind is follow_up, verify or empty."));
        if (draft.criteria.isEmpty())
            return invalid(
                QStringLiteral("The step \"%1\" has no criteria.").arg(draft.title.trimmed()));
        for (const QString& text : draft.criteria) {
            if (text.trimmed().isEmpty())
                return invalid(QStringLiteral("A criterion is empty."));
            if (text.toUtf8().size() > 2000)
                return invalid(QStringLiteral("A criterion is longer than 2000 bytes."));
        }
        criteria += draft.criteria.size();
    }
    if (criteria > maximumCriteria)
        return invalid(QStringLiteral("A task has at most %1 criteria, its steps' together.")
                           .arg(maximumCriteria));
    return std::nullopt;
}

int criteriaCount(const Task& task, const int step) {
    return static_cast<int>(std::count_if(task.criteria.cbegin(), task.criteria.cend(),
                                          [step](const Criterion& c) { return c.step == step; }));
}

int metCount(const Task& task, const int step) {
    return static_cast<int>(
        std::count_if(task.criteria.cbegin(), task.criteria.cend(),
                      [step](const Criterion& c) { return c.step == step && c.met; }));
}

bool done(const Task& task, const int step) {
    if (step < 0 || step >= task.steps.size())
        return false;
    if (task.state == state::ready || task.state == state::done)
        return true;
    const int total = criteriaCount(task, step);
    return total > 0 && metCount(task, step) == total;
}

int current(const Task& task) {
    if (task.state != state::inProgress && task.state != state::blocked)
        return -1;
    for (int step = 0; step < task.steps.size(); ++step)
        if (!done(task, step))
            return step;
    return -1;
}

bool validKind(const QString& kind) {
    return kind == step_kind::plain || kind == step_kind::followUp || kind == step_kind::verify;
}

void ensure(Task& task) {
    if (!task.steps.isEmpty())
        return;
    task.steps.append({.title = task.title});
    for (Criterion& criterion : task.criteria)
        criterion.step = 0;
}

void append(Task& task, const Step& step, const QList<Criterion>& criteria) {
    const int index = static_cast<int>(task.steps.size());
    task.steps.append(step);
    for (Criterion criterion : criteria) {
        criterion.step = index;
        task.criteria.append(criterion);
    }
}

void remove(Task& task, const int step) {
    if (step < 0 || step >= task.steps.size())
        return;
    task.steps.removeAt(step);
    task.criteria.removeIf([step](const Criterion& criterion) { return criterion.step == step; });
    for (Criterion& criterion : task.criteria)
        if (criterion.step > step)
            --criterion.step;
}

void appendCriterion(Task& task, const QString& text, const bool met) {
    task.criteria.append(
        {.text = text, .met = met, .step = static_cast<int>(task.steps.size()) - 1});
}

void replaceCriteria(Task& task, const QStringList& texts) {
    QList<Criterion> criteria;
    int step = task.steps.isEmpty() ? -1 : 0;
    for (const QString& text : texts) {
        const QString trimmed = text.trimmed();
        Criterion next{.text = trimmed, .step = step};
        for (const Criterion& criterion : task.criteria)
            if (criterion.text == trimmed) {
                // An unchanged criterion keeps its mark, and its step unless that would put
                // the steps out of order.
                next.met = criterion.met;
                if (criterion.step >= step)
                    next.step = criterion.step;
                break;
            }
        step = next.step;
        criteria.append(next);
    }
    task.criteria = criteria;
}

void normalize(Task& task) {
    if (task.steps.size() > maximumSteps)
        task.steps.resize(maximumSteps);
    if (task.steps.isEmpty()) {
        for (Criterion& criterion : task.criteria)
            criterion.step = -1;
        return;
    }
    const int last = static_cast<int>(task.steps.size()) - 1;
    int step = 0;
    for (Criterion& criterion : task.criteria) {
        step = std::clamp(std::max(criterion.step, step), 0, last);
        criterion.step = step;
    }
}

QStringList briefLines(const Task& task, const bool marks) {
    QStringList lines;
    const int now = current(task);
    int heading = -2;
    for (int index = 0; index < task.criteria.size(); ++index) {
        const Criterion& criterion = task.criteria.at(index);
        if (criterion.step >= 0 && criterion.step < task.steps.size() &&
            criterion.step != heading) {
            heading = criterion.step;
            const Step& step = task.steps.at(heading);
            const QString kind = step.kind == step_kind::followUp ? QStringLiteral(" (follow-up)")
                                 : step.kind == step_kind::verify ? QStringLiteral(" (verify)")
                                                                  : QString();
            lines << QStringLiteral("Step %1 of %2%3: %4%5")
                         .arg(heading + 1)
                         .arg(task.steps.size())
                         .arg(kind, step.title,
                              heading == now ? QStringLiteral(" (now)") : QString());
        }
        lines << (marks ? QStringLiteral("%1. [%2] %3")
                              .arg(index + 1)
                              .arg(criterion.met ? QStringLiteral("x") : QStringLiteral(" "))
                              .arg(criterion.text)
                        : QStringLiteral("%1. %2").arg(index + 1).arg(criterion.text));
    }
    return lines;
}

QJsonArray toJson(const Task& task) {
    QJsonArray result;
    for (const Step& step : task.steps) {
        QJsonObject json{{QStringLiteral("title"), step.title},
                         {QStringLiteral("kind"), step.kind}};
        if (!step.origin.isEmpty())
            json.insert(QStringLiteral("origin"), step.origin);
        result.append(json);
    }
    return result;
}

QList<Step> fromJson(const QJsonValue& value) {
    QList<Step> result;
    for (const QJsonValue& entry : value.toArray()) {
        const QJsonObject json = entry.toObject();
        const QString kind = json.value(QStringLiteral("kind")).toString();
        result.append({.title = json.value(QStringLiteral("title")).toString().left(300),
                       .kind = validKind(kind) ? kind : QString(),
                       .origin = json.value(QStringLiteral("origin")).toString().left(32)});
    }
    return result;
}

} // namespace faifocode::daemon::teams::steps
