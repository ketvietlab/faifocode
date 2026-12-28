// SPDX-License-Identifier: MPL-2.0
#include "teams/sdd/SpecKit.h"

#include <QJsonArray>

namespace faifocode::daemon::teams::sdd::spec_kit {
namespace {

QJsonObject statements(const QMap<QString, Statement>& entries) {
    QJsonObject result;
    for (auto entry = entries.cbegin(); entry != entries.cend(); ++entry)
        result.insert(entry.key(),
                      QJsonObject{{"text", entry->text},
                                  {"story", entry->story},
                                  {"references", QJsonArray::fromStringList(entry->references)}});
    return result;
}

QJsonObject groups(const Feature& feature) {
    QJsonObject result;
    const auto requirements = statements(feature.requirements);
    const auto scenarios = statements(feature.scenarios);
    for (const auto& group : feature.groups) {
        QJsonArray tasks;
        for (const auto& task : group.tasks) {
            QJsonObject coverage;
            for (const auto& pair : task.covers)
                coverage.insert(pair, QJsonArray{requirements.value(pair.section(u'/', 0, 0)),
                                                 scenarios.value(pair.section(u'/', 1, 1))});
            const auto story = feature.stories.value(task.story);
            tasks.append(QJsonObject{{"id", task.id},
                                     {"title", task.title},
                                     {"story", task.story},
                                     {"story_title", story.title},
                                     {"story_test", story.independentTest},
                                     {"story_priority", story.priority},
                                     {"parallel", task.parallel},
                                     {"coverage", coverage},
                                     {"acceptance", QJsonArray::fromStringList(task.acceptance)},
                                     {"verification", task.verification}});
        }
        result.insert(group.id,
                      QJsonObject{{"title", group.title},
                                  {"lane", group.lane},
                                  {"dependencies", QJsonArray::fromStringList(group.dependencies)},
                                  {"tasks", tasks}});
    }
    return result;
}

QJsonArray changes(const QJsonObject& before, const QJsonObject& after,
                   bool groupsChanged = false) {
    auto ids = before.keys() + after.keys();
    ids.removeDuplicates();
    ids.sort();
    QJsonArray result;
    for (const auto& id : ids) {
        const auto prior = before.value(id);
        const auto next = after.value(id);
        const QString change = prior.isUndefined()              ? "added"
                               : next.isUndefined()             ? "removed"
                               : prior != next || groupsChanged ? "changed"
                                                                : "unchanged";
        QJsonObject row{{"id", id}, {"change", change}};
        if (change != "unchanged") {
            if (const auto deps = prior.toObject().value("dependencies"); !deps.isUndefined())
                row.insert("before_dependencies", deps);
            if (const auto deps = next.toObject().value("dependencies"); !deps.isUndefined())
                row.insert("after_dependencies", deps);
        }
        result.append(row);
    }
    return result;
}

} // namespace

QJsonObject describeAmendment(const Feature& approved, const Feature& proposed,
                              bool projectRulesChanged) {
    const auto beforeOutcomes = statements(approved.outcomes);
    const auto afterOutcomes = statements(proposed.outcomes);
    auto groupChanges = changes(groups(approved), groups(proposed),
                                projectRulesChanged || beforeOutcomes != afterOutcomes);
    QMap<QString, qsizetype> rows;
    for (qsizetype index = 0; index < groupChanges.size(); ++index)
        rows.insert(groupChanges.at(index)["id"].toString(), index);
    // The reader orders groups by dependency. A replacement changes the prerequisite
    // task identity, so a dependent must receive a new mapping as well.
    for (const auto& group : proposed.groups) {
        const auto index = rows.value(group.id);
        auto row = groupChanges.at(index).toObject();
        if (row.value("change") != "unchanged")
            continue;
        for (const auto& dependency : group.dependencies) {
            if (groupChanges.at(rows.value(dependency))["change"] == "unchanged")
                continue;
            const auto dependencies = QJsonArray::fromStringList(group.dependencies);
            row.insert("change", "changed");
            row.insert("before_dependencies", dependencies);
            row.insert("after_dependencies", dependencies);
            row.insert("replacement_dependency", dependency);
            groupChanges.replace(index, row);
            break;
        }
    }
    return {{"requirements",
             changes(statements(approved.requirements), statements(proposed.requirements))},
            {"scenarios", changes(statements(approved.scenarios), statements(proposed.scenarios))},
            {"outcomes", changes(beforeOutcomes, afterOutcomes)},
            {"groups", groupChanges},
            {"project_rules_changed", projectRulesChanged}};
}

} // namespace faifocode::daemon::teams::sdd::spec_kit
