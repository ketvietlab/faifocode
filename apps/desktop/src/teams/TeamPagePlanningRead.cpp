// SPDX-License-Identifier: MPL-2.0
// Reading team.planning.overview for the planning card.
#include "teams/TeamPage.h"

#include "teams/TeamDirectory.h"

#include <QJsonObject>
#include <QPointer>

namespace faifocode {

// A read is for one team revision: the engine raises it whenever the view changes.
QString TeamPage::planningViewKey(const QJsonObject& team) const {
    const auto summary = team.value(QStringLiteral("planning_view")).toObject();
    if (summary.isEmpty())
        return {};
    return QStringLiteral("%1:%2")
        .arg(summary.value(QStringLiteral("round")).toInteger())
        .arg(team.value(QStringLiteral("revision")).toInteger());
}

void TeamPage::readPlanningView() {
    const auto team = teams_->team(teamId_);
    if (!teams_->isAvailable()) {
        // Read again after a reconnection, whatever the revision.
        planningViewKey_.clear();
        planningViewFailed_ = false;
        return;
    }
    if (!team || !usesPlanningView(*team))
        return;
    const auto key = planningViewKey(*team);
    if (key.isEmpty() || key == planningViewKey_ || !planningViewReading_.isEmpty())
        return;
    planningViewReading_ = key;
    teams_->request(
        QStringLiteral("team.planning.overview"), {{"team_id", teamId_}},
        [page = QPointer<TeamPage>(this), key](const QJsonObject& result, const QString& error) {
            if (!page)
                return;
            page->planningViewReading_.clear();
            const auto view = result.value(QStringLiteral("planning")).toObject();
            const bool failed =
                !error.isEmpty() || !result.value(QStringLiteral("ok")).toBool() || view.isEmpty();
            page->planningViewKey_ = key;
            // An answer that says the same keeps the card, and the keyboard's place in it.
            const bool same =
                failed == page->planningViewFailed_ && (failed || view == page->planningView_);
            page->planningViewFailed_ = failed;
            // A view that could not be read again may invite the owner to approve something old.
            page->planningView_ = failed ? QJsonObject{} : view;
            if (!same) {
                page->rebuildSections({Section::Planning});
                // The filter's note about archived tasks is from the view.
                if (page->planFilter_.active())
                    page->rebuildSections({Section::Tasks});
            }
            // The team moved on while the answer was on its way.
            page->readPlanningView();
        });
}

void TeamPage::retryPlanningView() {
    planningViewKey_.clear();
    planningViewFailed_ = false;
    if (!teams_->isAvailable())
        teams_->refresh();
    rebuildSections({Section::Planning});
}

} // namespace faifocode
