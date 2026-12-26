#include "teams/TeamSteps.h"
#include "teams/sdd/ArtifactReader.h"

#include <set>
#include <utility>

namespace faifocode::daemon::teams::sdd {
namespace {

using detail::report;

bool checkCoverage(Artifacts& artifacts) {
    QMap<QString, Source> scenarios;
    for (const auto& requirements : std::as_const(artifacts.requirements)) {
        for (const auto& requirement : requirements) {
            for (const auto& scenario : requirement.scenarios)
                scenarios.insert(requirement.id + u'/' + scenario.id, scenario.source);
        }
    }
    QSet<QString> covered;
    bool valid = true;
    for (const auto& deliverable : std::as_const(artifacts.checklist)) {
        for (const auto& item : deliverable.items) {
            for (const auto& pair : item.covers) {
                if (!scenarios.contains(pair)) {
                    report(artifacts, item.source,
                           QStringLiteral("Reference a scenario under its own requirement: %1.")
                               .arg(pair));
                    valid = false;
                } else {
                    covered.insert(pair);
                }
            }
        }
    }
    for (auto scenario = scenarios.cbegin(); scenario != scenarios.cend(); ++scenario) {
        if (!covered.contains(scenario.key())) {
            report(artifacts, scenario.value(),
                   QStringLiteral("Cover %1 with a checklist item.").arg(scenario.key()));
            valid = false;
        }
    }
    return valid;
}

bool checkDependencies(Artifacts& artifacts, const QMap<QString, const Deliverable*>& deliverables,
                       QStringList& order) {
    QMap<QString, qsizetype> incoming;
    QMultiMap<QString, QString> dependents;
    bool valid = true;
    for (const auto* deliverable : deliverables) {
        auto& count = incoming[deliverable->id];
        QSet<QString> seen;
        for (const auto& dependency : deliverable->dependencies) {
            if (dependency == deliverable->id || !deliverables.contains(dependency) ||
                seen.contains(dependency)) {
                report(
                    artifacts, deliverable->source,
                    QStringLiteral("Use a distinct existing prerequisite ID: %1.").arg(dependency));
                valid = false;
                continue;
            }
            seen.insert(dependency);
            dependents.insert(dependency, deliverable->id);
            ++count;
        }
    }
    std::set<QString> ready;
    for (auto entry = incoming.cbegin(); entry != incoming.cend(); ++entry) {
        if (entry.value() == 0)
            ready.insert(entry.key());
    }
    while (!ready.empty()) {
        const auto id = *ready.begin();
        ready.erase(ready.begin());
        order.append(id);
        for (auto dependent = dependents.lowerBound(id);
             dependent != dependents.cend() && dependent.key() == id; ++dependent) {
            if (--incoming[dependent.value()] == 0)
                ready.insert(dependent.value());
        }
    }
    for (auto entry = incoming.cbegin(); entry != incoming.cend(); ++entry) {
        if (entry.value() != 0) {
            report(artifacts, deliverables.value(entry.key())->source,
                   QStringLiteral("Break the prerequisite cycle blocking %1.").arg(entry.key()));
            valid = false;
        }
    }
    return valid;
}

bool describe(Artifacts& artifacts, const Deliverable& deliverable,
              DeliverableDescription& description) {
    description.id = deliverable.id;
    description.title = deliverable.title;
    description.lane = deliverable.lane;
    description.dependencies = deliverable.dependencies;
    description.dependencies.sort();

    StepDescription grouped{{}, QStringLiteral("Verify"), {}, true};
    qsizetype explicitVerify = 0;
    bool valid = deliverable.title.toUtf8().size() <= 300;
    if (!valid)
        report(artifacts, deliverable.source,
               QStringLiteral("Limit the deliverable title to 300 bytes."));
    for (const auto& item : deliverable.items) {
        StepDescription step{{item.id}, item.title, item.acceptance, item.verify};
        step.criterionItemIds.fill(item.id, item.acceptance.size());
        description.steps.append(step);
        if (item.verify) {
            ++explicitVerify;
            if (&item != &deliverable.items.last()) {
                report(artifacts, item.source, QStringLiteral("Place the kind=verify item last."));
                valid = false;
            }
        }
        if (!item.verification.isEmpty()) {
            grouped.itemIds.append(item.id);
            grouped.criteria.append(item.verification);
            grouped.criterionItemIds.append(QStringList(item.verification.size(), item.id));
        }
    }
    const bool hasGroupedVerification = !grouped.criteria.isEmpty();
    if (explicitVerify > 1 || (explicitVerify == 1) == hasGroupedVerification) {
        report(artifacts, deliverable.source,
               QStringLiteral("Use one final kind=verify item or indented Verify: lines."));
        valid = false;
    }
    if (hasGroupedVerification)
        description.steps.append(grouped);
    QList<steps::Draft> drafts;
    for (const auto& step : std::as_const(description.steps)) {
        drafts.append(
            {step.title, step.verify ? QStringLiteral("verify") : QString{}, step.criteria});
    }
    if (const auto error = steps::check(drafts, 0, 0)) {
        report(artifacts, deliverable.source, error->message);
        valid = false;
    }
    return valid;
}

} // namespace

Validation validateArtifacts(const QList<Entry>& snapshot, const QString& changeId,
                             const QSet<QString>& lanes) {
    Validation result;
    result.artifacts = readArtifacts(snapshot, changeId);
    auto& artifacts = result.artifacts;
    if (!artifacts.tasks.valid)
        return result;

    QMap<QString, const Deliverable*> deliverables;
    for (const auto& deliverable : std::as_const(artifacts.checklist))
        deliverables.insert(deliverable.id, &deliverable);

    QStringList order;
    bool valid = checkDependencies(artifacts, deliverables, order);
    QMap<QString, DeliverableDescription> descriptions;
    if (artifacts.specs.valid)
        valid &= checkCoverage(artifacts);
    for (const auto* deliverable : std::as_const(deliverables)) {
        if (!lanes.contains(deliverable->lane)) {
            report(artifacts, deliverable->source,
                   QStringLiteral("Choose an existing Team lane: %1.").arg(deliverable->lane));
            valid = false;
        }
        DeliverableDescription description;
        valid &= describe(artifacts, *deliverable, description);
        descriptions.insert(deliverable->id, std::move(description));
    }
    artifacts.tasks.valid = valid;
    if (valid && !artifacts.tasks.blocked && artifacts.diagnostics.isEmpty()) {
        for (const auto& id : order)
            result.deliverables.append(descriptions.take(id));
    }
    return result;
}

} // namespace faifocode::daemon::teams::sdd
