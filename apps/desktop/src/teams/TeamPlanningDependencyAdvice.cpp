// SPDX-License-Identifier: MPL-2.0
#include "teams/TeamPlanningDependencyAdvice.h"

#include "FaifoButton.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamPlanningParts.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QVBoxLayout>

namespace faifocode::team_planning {
namespace {

struct Tr {
    Q_DECLARE_TR_FUNCTIONS(TeamPlanningDependencyAdvice)
};

QString list(const QJsonValue& examples, int count, const QString& separator) {
    QStringList parts;
    for (const auto& id : examples.toArray())
        parts.append(id.toString());
    if (count > parts.size())
        parts.append(Tr::tr("%n more", nullptr, count - static_cast<int>(parts.size())));
    return parts.join(separator);
}

void line(QVBoxLayout* layout, const QString& text, const QString& name = {}) {
    auto* label = new team_page::Text(text, layout->parentWidget());
    label->setObjectName(name);
    label->setType(13);
    layout->addWidget(label);
}

void blockerLine(QVBoxLayout* layout, const QJsonObject& blocker) {
    const auto direct = blocker.value("direct").toInt();
    const auto indirect = blocker.value("indirect").toInt();
    const auto group = blocker.value("group").toString();
    const auto dependents = list(blocker.value("dependents"), direct, QStringLiteral(", "));
    const auto count = Tr::tr("%n directly", nullptr, direct);
    const auto downstream = Tr::tr("%n indirectly", nullptr, indirect);
    line(layout,
         Tr::tr("%1 blocks %2 and %3. Direct dependents include %4.")
             .arg(group, count, downstream, dependents),
         QStringLiteral("teamPlanningDependencyBlocker"));
}

} // namespace

void addDependencyAdvice(QVBoxLayout* layout, const QJsonObject& validation) {
    const auto advice = validation.value("dependency_advice").toObject();
    const auto state = advice.value("state").toString();
    if (state.isEmpty())
        return;
    auto* panel = new Callout(QStringLiteral("plain"), layout->parentWidget());
    panel->setObjectName(QStringLiteral("teamPlanningDependencyAdvice"));
    auto* body = new QVBoxLayout(panel);
    using team_page::px;
    body->setContentsMargins(px(14), px(10), px(14), px(10));
    body->setSpacing(px(5));
    auto* title = new team_page::Text(Tr::tr("Dependencies"), panel);
    title->setType(14, QFont::DemiBold);
    body->addWidget(title);
    layout->addWidget(panel);

    if (state == QStringLiteral("invalid")) {
        line(body, Tr::tr("Fix the prerequisites reported by the check to see dependency advice."));
        return;
    }
    if (state != QStringLiteral("available")) {
        line(body, Tr::tr("Dependency advice is unavailable for this graph."));
        return;
    }
    const auto length = advice.value("chain_length").toInt();
    line(body,
         Tr::tr("Longest chain (%n group(s)) · %1", nullptr, length)
             .arg(list(advice.value("chain"), length, QStringLiteral(" → "))),
         QStringLiteral("teamPlanningDependencyChain"));
    const auto ready = advice.value("ready_count").toInt();
    line(body,
         Tr::tr("%n group(s) can start · %1", nullptr, ready)
             .arg(list(advice.value("ready"), ready, QStringLiteral(", "))),
         QStringLiteral("teamPlanningDependencyReady"));
    const auto lanes = advice.value("ready_lane_count").toInt();
    if (lanes < ready)
        line(body, Tr::tr("Shared lanes limit this to %n simultaneous start(s).", nullptr, lanes));

    const auto blockers = advice.value("blockers").toArray();
    const auto shared = advice.value("shared_lanes").toArray();
    if (!blockers.isEmpty())
        blockerLine(body, blockers.first().toObject());
    if (advice.value("review_suggested").toBool())
        line(body, Tr::tr("Consider whether each prerequisite is needed. Approval can proceed "
                          "when the plan passes its checks."));

    if (blockers.size() < 2 && shared.isEmpty())
        return;
    auto* toggle =
        new faifo::Button(Tr::tr("Show dependency details"), faifo::ButtonVariant::Ghost, panel);
    toggle->setObjectName(QStringLiteral("teamPlanningDependencyDetails"));
    toggle->setControlSize(faifo::ControlSize::Small);
    toggle->setCheckable(true);
    body->addWidget(toggle, 0, Qt::AlignLeft);
    auto* details = new QWidget(panel);
    auto* rows = new QVBoxLayout(details);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(px(5));
    body->addWidget(details);
    details->hide();
    for (qsizetype index = 1; index < blockers.size(); ++index)
        blockerLine(rows, blockers.at(index).toObject());
    const auto remainingBlockers = advice.value("blocker_count").toInt() - blockers.size();
    if (remainingBlockers > 0)
        line(rows,
             Tr::tr("%n more blocking group(s)", nullptr, static_cast<int>(remainingBlockers)));
    for (const auto& value : shared) {
        const auto lane = value.toObject();
        const auto groups = list(lane.value("groups"), lane.value("count").toInt(), ", ");
        line(rows, Tr::tr("%1 shares one lane · %2").arg(lane.value("lane").toString(), groups));
    }
    const auto remainingLanes = advice.value("shared_lane_count").toInt() - shared.size();
    if (remainingLanes > 0)
        line(rows, Tr::tr("%n more shared lane(s)", nullptr, static_cast<int>(remainingLanes)));
    QObject::connect(toggle, &QAbstractButton::toggled, details, [toggle, details](bool open) {
        toggle->setText(open ? Tr::tr("Hide dependency details")
                             : Tr::tr("Show dependency details"));
        details->setVisible(open);
    });
}

void readDependencyAdvice(QVBoxLayout* layout, TeamDirectory* teams, const QString& teamId,
                          qint64 round, const QJsonObject& sdd) {
    const auto revision = sdd.value("revision").toInteger(-1);
    const auto head = sdd.value("head").toString();
    const auto state = sdd.value("state").toString();
    if (!teams->isAvailable() || teams->isReadOnly() || sdd.value("planning_sdd_version") != 2 ||
        round <= 0 || revision < 0 || head.isEmpty() || (state != "checked" && state != "invalid"))
        return;
    auto* slot = new QWidget(layout->parentWidget());
    slot->hide();
    auto* body = new QVBoxLayout(slot);
    body->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(slot);
    teams->request(QStringLiteral("team.planning.sdd.get"),
                   {{"team_id", teamId},
                    {"number", round},
                    {"expected_revision", revision},
                    {"planning_sdd_version", 2}},
                   [body, live = QPointer(slot), round, revision, head](const QJsonObject& result,
                                                                        const QString& error) {
                       if (!live || !error.isEmpty() || !result.value("ok").toBool())
                           return;
                       const auto record = result.value("sdd").toObject();
                       if (record.value("number") == round &&
                           record.value("revision") == revision &&
                           record.value("head").toString() == head &&
                           record.value("planning_sdd_version") == 2) {
                           addDependencyAdvice(body, record.value("validation").toObject());
                           live->setVisible(body->count() > 0);
                       }
                   });
}

} // namespace faifocode::team_planning
