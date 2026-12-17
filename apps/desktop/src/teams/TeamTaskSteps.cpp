#include "teams/TeamTaskSteps.h"

#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoIcon.h"
#include "FaifoIcons.h"
#include "FaifoTokens.h"
#include "teams/TeamPageParts.h"

#include <algorithm>

#include <QHBoxLayout>
#include <QJsonArray>
#include <QVBoxLayout>

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;

QColor token(const QStringView name) {
    return faifo::Tokens::color(name, faifo::Appearance::instance().theme());
}

struct StepView final {
    QString title;
    QString kind;
    QList<QJsonObject> criteria;
    int met{0};
    bool done{false};
};

// The daemon's rule: a step is done when it has criteria and all are met, or when the task is
// Ready or Done.
QList<StepView> stepsOf(const QJsonObject& task) {
    QList<StepView> steps;
    for (const QJsonValue& value : task.value(QStringLiteral("steps")).toArray())
        steps.append({.title = value.toObject().value(QStringLiteral("title")).toString(),
                      .kind = value.toObject().value(QStringLiteral("kind")).toString()});
    for (const QJsonValue& value : task.value(QStringLiteral("criteria")).toArray()) {
        const QJsonObject criterion = value.toObject();
        const int step = criterion.value(QStringLiteral("step")).toInt(-1);
        if (step < 0 || step >= steps.size())
            continue;
        steps[step].criteria.append(criterion);
        steps[step].met += criterion.value(QStringLiteral("met")).toBool() ? 1 : 0;
    }
    const QString state = task.value(QStringLiteral("state")).toString();
    const bool finished = state == QStringLiteral("ready") || state == QStringLiteral("done");
    for (StepView& step : steps)
        step.done = finished || (!step.criteria.isEmpty() && step.met == step.criteria.size());
    return steps;
}

int currentOf(const QJsonObject& task, const QList<StepView>& steps) {
    const int current = task.value(QStringLiteral("current_step")).toInt(-1);
    return current >= 0 && current < steps.size() ? current : -1;
}

} // namespace

bool TeamTaskSteps::hasSteps(const QJsonObject& task) {
    return !task.value(QStringLiteral("steps")).toArray().isEmpty();
}

QString TeamTaskSteps::currentStepText(const QJsonObject& task) {
    const QList<StepView> steps = stepsOf(task);
    const int current = currentOf(task, steps);
    if (current < 0)
        return {};
    return tr("Step %1 of %2: %3").arg(current + 1).arg(steps.size()).arg(steps.at(current).title);
}

int TeamTaskSteps::stepsDone(const QJsonObject& task) {
    const QList<StepView> steps = stepsOf(task);
    return static_cast<int>(
        std::count_if(steps.begin(), steps.end(), [](const StepView& step) { return step.done; }));
}

bool TeamTaskSteps::stepsRemovable(const QJsonObject& task) {
    const QString state = task.value(QStringLiteral("state")).toString();
    return !state.isEmpty() && state != QStringLiteral("done") &&
           task.value(QStringLiteral("steps")).toArray().size() > 1;
}

void TeamTaskSteps::addCriterion(QBoxLayout* column, const QJsonObject& criterion,
                                 QWidget* parent) {
    const bool done = criterion.value(QStringLiteral("met")).toBool();
    auto* line = new QHBoxLayout;
    line->setSpacing(px(10));
    // Not colour alone: the icon differs and says so to a screen reader.
    auto* mark =
        new faifo::Icon(done ? QStringLiteral("check") : QStringLiteral("circle"), 14, parent);
    mark->setColor(token(done ? u"success" : u"text-muted"));
    mark->setAccessibleName(done ? tr("Met") : tr("Not met yet"));
    line->addWidget(mark, 0, Qt::AlignTop);
    auto* text = new Text(criterion.value(QStringLiteral("text")).toString(), parent);
    text->setObjectName(QStringLiteral("teamTaskCriterion"));
    line->addWidget(text, 1);
    column->addLayout(line);
}

TeamTaskSteps::TeamTaskSteps(const QJsonObject& task, QSet<int>* opened, QWidget* parent)
    : QWidget(parent) {
    setObjectName(QStringLiteral("teamTaskSteps"));
    const QList<StepView> steps = stepsOf(task);
    const int current = currentOf(task, steps);
    const bool removable = stepsRemovable(task);
    int done = 0;
    int met = 0;
    int criteria = 0;
    for (const StepView& step : steps) {
        done += step.done ? 1 : 0;
        met += step.met;
        criteria += static_cast<int>(step.criteria.size());
    }
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(px(10));

    auto* title = new QHBoxLayout;
    title->setSpacing(px(8));
    auto* heading = new Text(tr("Steps"), this, Text::Fit::Elide);
    heading->setObjectName(QStringLiteral("teamTaskStepsHeading"));
    heading->setType(14, QFont::Medium);
    title->addWidget(heading);
    auto* count = new Text(tr("%1 of %2 done · %3 of %4 criteria met")
                               .arg(done)
                               .arg(steps.size())
                               .arg(met)
                               .arg(criteria),
                           this, Text::Fit::Elide);
    count->setObjectName(QStringLiteral("teamTaskStepsCount"));
    count->setTone(QStringLiteral("text-secondary"));
    title->addWidget(count, 1);
    column->addLayout(title);

    for (int index = 0; index < steps.size(); ++index) {
        const StepView& step = steps.at(index);
        const bool now = index == current;
        const bool open = now != opened->contains(index);
        auto* row = new QHBoxLayout;
        row->setSpacing(px(10));
        // The Now badge says which step runs; the icon's colour only repeats it.
        auto* mark = new faifo::Icon(step.done ? faifo::Icons::codeForLucide(u"circle-check")
                                               : QStringLiteral("circle"),
                                     16, this);
        mark->setColor(token(step.done ? u"success" : now ? u"accent" : u"text-muted"));
        mark->setAccessibleName(step.done ? tr("Done")
                                : now     ? tr("In progress")
                                          : tr("Not started"));
        row->addWidget(mark, 0, Qt::AlignTop);

        auto* body = new QVBoxLayout;
        body->setSpacing(px(4));
        auto* name = new Text(tr("Step %1 · %2").arg(index + 1).arg(step.title), this);
        name->setObjectName(QStringLiteral("teamTaskStepTitle"));
        name->setType(13, now ? QFont::Medium : QFont::Normal);
        body->addWidget(name);
        auto* badges = new QHBoxLayout;
        badges->setSpacing(px(6));
        if (now)
            badges->addWidget(new faifo::Badge(tr("Now"), faifo::BadgeTone::Accent, this));
        if (step.kind == QStringLiteral("follow_up"))
            badges->addWidget(new faifo::Badge(tr("Follow-up"), faifo::BadgeTone::Info, this));
        if (step.kind == QStringLiteral("verify"))
            badges->addWidget(
                new faifo::Badge(tr("Verification"), faifo::BadgeTone::Neutral, this));
        if (badges->count() > 0) {
            badges->addStretch();
            body->addLayout(badges);
        } else {
            delete badges;
        }
        row->addLayout(body, 1);

        auto* tally = new Text(QStringLiteral("%1/%2").arg(step.met).arg(step.criteria.size()),
                               this, Text::Fit::Elide);
        tally->setObjectName(QStringLiteral("teamTaskStepCount"));
        tally->setTone(QStringLiteral("text-secondary"));
        tally->setType(12);
        row->addWidget(tally, 0, Qt::AlignTop);
        if (removable) {
            auto* remove = new faifo::IconButton(faifo::Icons::icon(u"trash"),
                                                 tr("Remove step %1").arg(index + 1), this);
            remove->setObjectName(QStringLiteral("teamTaskStepRemove"));
            connect(remove, &QAbstractButton::clicked, this,
                    [this, index] { emit removeRequested(index); });
            row->addWidget(remove, 0, Qt::AlignTop);
        }
        auto* fold = new faifo::IconButton(faifo::Icons::icon(faifo::Icons::codeForLucide(
                                               open ? u"chevron-down" : u"chevron-right")),
                                           open ? tr("Hide criteria") : tr("Show criteria"), this);
        fold->setObjectName(QStringLiteral("teamTaskStepFold"));
        connect(fold, &QAbstractButton::clicked, this, [this, opened, index] {
            if (!opened->remove(index))
                opened->insert(index);
            emit toggled();
        });
        row->addWidget(fold, 0, Qt::AlignTop);
        column->addLayout(row);

        if (!open)
            continue;
        auto* list = new QVBoxLayout;
        list->setContentsMargins(px(26), 0, 0, 0);
        list->setSpacing(px(8));
        for (const QJsonObject& criterion : step.criteria)
            addCriterion(list, criterion, this);
        if (step.criteria.isEmpty()) {
            auto* none = new Text(tr("No criteria; done when the task is ready."), this);
            none->setTone(QStringLiteral("text-muted"));
            none->setType(12);
            list->addWidget(none);
        }
        column->addLayout(list);
    }
}

} // namespace faifocode
