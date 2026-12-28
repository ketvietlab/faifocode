// SPDX-License-Identifier: MPL-2.0
#include "teams/sdd/SpecKitDependencyAdvice.h"
#include "teams/sdd/SpecKitReader.h"

#include <set>

namespace faifocode::daemon::teams::sdd::spec_kit {
namespace {

using Pairs = QMap<QString, Source>;

Pairs checkSpecification(Feature& result) {
    Pairs pairs;
    QSet<QString> storiesWithScenarios;
    QSet<QString> coveredScenarios;
    QSet<QString> measuredRequirements;
    for (const auto& scenario : result.scenarios)
        storiesWithScenarios.insert(scenario.story);
    for (auto story = result.stories.cbegin(); story != result.stories.cend(); ++story)
        if (!storiesWithScenarios.contains(story.key()))
            issue(result, story->source,
                  QStringLiteral("Give the story at least one acceptance scenario."), story.key());

    for (auto requirement = result.requirements.cbegin(); requirement != result.requirements.cend();
         ++requirement) {
        if (!result.stories.contains(requirement->story))
            issue(result, requirement->source, QStringLiteral("Reference an existing user story."),
                  requirement.key());
        for (const auto& id : requirement->references) {
            const auto scenario = result.scenarios.constFind(id);
            const auto pair = requirement.key() + u'/' + id;
            if (scenario == result.scenarios.cend() || scenario->story != requirement->story ||
                pairs.contains(pair)) {
                issue(
                    result, requirement->source,
                    QStringLiteral("Reference each scenario once under its own story: %1.").arg(id),
                    requirement.key());
            } else {
                pairs.insert(pair, requirement->source);
                coveredScenarios.insert(id);
            }
        }
    }
    for (auto scenario = result.scenarios.cbegin(); scenario != result.scenarios.cend(); ++scenario)
        if (!coveredScenarios.contains(scenario.key()))
            issue(result, scenario->source,
                  QStringLiteral("Cover the scenario with a requirement in its story."),
                  scenario.key());
    for (auto outcome = result.outcomes.cbegin(); outcome != result.outcomes.cend(); ++outcome)
        for (const auto& id : outcome->references) {
            if (!result.requirements.contains(id))
                issue(result, outcome->source,
                      QStringLiteral("Reference an existing requirement: %1.").arg(id),
                      outcome.key());
            else
                measuredRequirements.insert(id);
        }
    for (auto requirement = result.requirements.cbegin(); requirement != result.requirements.cend();
         ++requirement)
        if (!measuredRequirements.contains(requirement.key()))
            issue(result, requirement->source,
                  QStringLiteral("Trace the requirement to a success criterion."),
                  requirement.key());
    return pairs;
}

void checkCoverage(Feature& result, const Pairs& pairs) {
    for (const auto& group : result.groups)
        for (const auto& task : group.tasks) {
            if (!result.stories.contains(task.story))
                issue(result, task.source, QStringLiteral("Reference an existing user story."),
                      task.id);
            QSet<QString> seen;
            for (const auto& pair : task.covers) {
                const auto requirement = result.requirements.constFind(pair.section(u'/', 0, 0));
                if (seen.contains(pair) || !pairs.contains(pair) ||
                    requirement->story != task.story)
                    issue(result, task.coverageSource,
                          QStringLiteral("Cover each valid pair once under its own story: %1.")
                              .arg(pair),
                          task.id);
                else
                    result.coverage[pair].append(task.id);
                seen.insert(pair);
            }
        }
    for (auto pair = pairs.cbegin(); pair != pairs.cend(); ++pair)
        if (!result.coverage.contains(pair.key()))
            issue(result, pair.value(),
                  QStringLiteral("Cover the declared pair with a task: %1.").arg(pair.key()),
                  pair.key());
    for (auto& tasks : result.coverage)
        tasks.sort();
}

bool orderGroups(Feature& result) {
    QMap<QString, qsizetype> positions;
    QMap<QString, qsizetype> incoming;
    QMultiMap<QString, QString> dependents;
    for (qsizetype position = 0; position < result.groups.size(); ++position)
        positions.insert(result.groups.at(position).id, position);

    std::set<QString> ready;
    bool valid = true;
    for (const auto& group : result.groups) {
        auto& count = incoming[group.id];
        QSet<QString> seen;
        for (const auto& id : group.dependencies) {
            if (id == group.id || !positions.contains(id) || seen.contains(id)) {
                valid = false;
                issue(result, group.source,
                      QStringLiteral("Use a distinct existing prerequisite: %1.").arg(id),
                      group.id);
            } else {
                dependents.insert(id, group.id);
                ++count;
            }
            seen.insert(id);
        }
        if (count == 0)
            ready.insert(group.id);
    }

    QList<Group> ordered;
    while (!ready.empty()) {
        const QString id = *ready.begin();
        ready.erase(ready.begin());
        ordered.append(result.groups.at(positions.value(id)));
        const auto end = dependents.upperBound(id);
        for (auto next = dependents.lowerBound(id); next != end; ++next)
            if (--incoming[*next] == 0)
                ready.insert(*next);
    }
    for (auto group = incoming.cbegin(); group != incoming.cend(); ++group)
        if (*group != 0)
            issue(result, result.groups.at(positions.value(group.key())).source,
                  QStringLiteral("Break the prerequisite cycle blocking this deliverable."),
                  group.key());
    if (ordered.size() != result.groups.size())
        return false;
    result.groups = std::move(ordered);
    return valid;
}

} // namespace

void analyze(Feature& result) {
    result.analyze.blocked = result.tasks.blocked || !result.tasks.valid;
    result.analyze.presence = Presence::Present;
    if (result.specify.valid) {
        const auto pairs = checkSpecification(result);
        if (result.tasks.valid)
            checkCoverage(result, pairs);
    }
    if (result.tasks.valid) {
        if (orderGroups(result))
            result.dependencyAdvice = dependencyAdvice(result.groups);
        else
            result.dependencyAdvice = {{"state", "invalid"}};
    }
    result.analyze.valid = !result.analyze.blocked && result.issues.isEmpty();
    if (!result.analyze.valid) {
        result.groups.clear();
        result.coverage.clear();
    }
}

} // namespace faifocode::daemon::teams::sdd::spec_kit
