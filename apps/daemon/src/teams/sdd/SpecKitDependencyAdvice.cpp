// SPDX-License-Identifier: MPL-2.0
#include "teams/sdd/SpecKitDependencyAdvice.h"

#include <QBitArray>
#include <QJsonArray>

#include <algorithm>
#include <numeric>
#include <ranges>

namespace faifocode::daemon::teams::sdd::spec_kit {
namespace {

// A valid group owns at least one unique T000–T999 task. Keep the limit here
// as well so changes to the document syntax cannot silently raise the cost.
constexpr qsizetype maxGroups = 1000;
constexpr qsizetype maxExamples = 8;

struct Reach {
    QList<qsizetype> direct;
    qsizetype indirectCount = 0;
    qsizetype chainLength = 1;
    qsizetype next = -1;
};

QJsonArray examples(const QList<qsizetype>& indexes, const QList<Group>& groups) {
    QJsonArray result;
    for (const auto index : std::views::take(indexes, maxExamples))
        result.append(groups.at(index).id);
    return result;
}

} // namespace

QJsonObject dependencyAdvice(const QList<Group>& groups) {
    const qsizetype count = groups.size();
    if (count == 0)
        return {};
    if (count > maxGroups)
        return {{"state", "too_large"}};

    QHash<QString, qsizetype> positions;
    for (qsizetype index = 0; index < count; ++index)
        positions.insert(groups.at(index).id, index);

    // Fill each outgoing list in ID order, independent of document order.
    QList<qsizetype> byId(count);
    std::iota(byId.begin(), byId.end(), qsizetype{0});
    std::ranges::sort(byId, {}, [&](qsizetype index) { return groups.at(index).id; });
    QList<Reach> impact(count);
    QList<qsizetype> ready;
    QMap<QString, QList<qsizetype>> readyByLane;
    for (const auto index : byId) {
        const auto& group = groups.at(index);
        if (group.dependencies.isEmpty()) {
            ready.append(index);
            readyByLane[group.lane].append(index);
        }
        for (const auto& dependency : group.dependencies)
            impact[positions.value(dependency)].direct.append(index);
    }

    // Bit-set union counts shared descendants once, including diamonds. Reverse
    // topological order also makes the longest suffix available at every edge.
    QList<QBitArray> descendants(count, QBitArray(count));
    for (qsizetype index = count; index-- > 0;) {
        auto& reach = impact[index];
        auto& bits = descendants[index];
        for (const auto child : reach.direct) {
            bits |= descendants.at(child);
            bits.setBit(child);
            if (impact.at(child).chainLength + 1 > reach.chainLength) {
                reach.chainLength = impact.at(child).chainLength + 1;
                reach.next = child;
            }
        }
        reach.indirectCount = bits.count(true) - reach.direct.size();
    }

    const auto longest = std::ranges::max_element(
        byId, {}, [&](qsizetype index) { return impact.at(index).chainLength; });
    QList<qsizetype> chain;
    for (auto index = *longest; index >= 0; index = impact.at(index).next)
        chain.append(index);

    const auto totalImpact = [&](qsizetype index) {
        const auto& reach = impact.at(index);
        return reach.direct.size() + reach.indirectCount;
    };
    auto byImpact = byId;
    std::ranges::stable_sort(byImpact, std::ranges::greater{}, totalImpact);
    QJsonArray blockers;
    qsizetype blockerCount = 0;
    for (const auto index : byImpact) {
        if (totalImpact(index) == 0)
            break;
        ++blockerCount;
        if (blockers.size() == maxExamples)
            continue;
        const auto& reach = impact.at(index);
        blockers.append(QJsonObject{{"group", groups.at(index).id},
                                    {"direct", reach.direct.size()},
                                    {"indirect", reach.indirectCount},
                                    {"dependents", examples(reach.direct, groups)}});
    }

    QJsonArray sharedLanes;
    qsizetype sharedLaneCount = 0;
    for (auto lane = readyByLane.cbegin(); lane != readyByLane.cend(); ++lane) {
        if (lane->size() < 2)
            continue;
        ++sharedLaneCount;
        if (sharedLanes.size() < maxExamples)
            sharedLanes.append(QJsonObject{{"lane", lane.key()},
                                           {"groups", examples(*lane, groups)},
                                           {"count", lane->size()}});
    }

    return {{"state", "available"},
            {"chain_length", chain.size()},
            {"chain", examples(chain, groups)},
            {"ready_count", ready.size()},
            {"ready", examples(ready, groups)},
            {"ready_lane_count", readyByLane.size()},
            {"shared_lane_count", sharedLaneCount},
            {"shared_lanes", sharedLanes},
            {"blocker_count", blockerCount},
            {"blockers", blockers},
            {"review_suggested", chain.size() >= 3 || totalImpact(byImpact.first()) >= 3}};
}

} // namespace faifocode::daemon::teams::sdd::spec_kit
