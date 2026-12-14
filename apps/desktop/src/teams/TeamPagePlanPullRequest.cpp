// SPDX-License-Identifier: MPL-2.0
// Planning by the leader's pull request
// (docs/decisions/2026-12-14-team-planning-by-pull-request.md): the owner opens planning, the
// leader commits the plan and opens its pull request, and the merge ends planning. Work already
// running carries on.
#include "teams/TeamPage.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"

#include <QDesktopServices>
#include <QUrl>
#include <QVBoxLayout>

namespace faifocode {
namespace {

using team_page::px;

// Only a plain https link opens in the browser.
QUrl pullRequestUrl(const QString& text) {
    const QUrl url(text, QUrl::StrictMode);
    return url.isValid() && url.scheme() == QStringLiteral("https") && !url.host().isEmpty() &&
                   url.userInfo().isEmpty()
               ? url
               : QUrl{};
}

} // namespace

void TeamPage::buildPullRequestPlanning(const QJsonObject& team) {
    const bool online = teams_->isAvailable();
    const bool supported = teams_->planPullRequestSupported();
    const bool planning = team.value("planning").toBool();
    const auto plan = team.value("plan_pull_request").toObject();
    const auto integration = team.value("integration_branch").toString();
    const bool repository =
        !team.value("repository").toString().isEmpty() && !integration.isEmpty();
    const auto url = pullRequestUrl(plan.value("url").toString());
    // An engine without planning by pull request still edits the older Markdown plan.
    if (!supported && !planning) {
        buildPlanDocument();
        return;
    }

    faifo::Banner* banner = nullptr;
    if (planning) {
        const auto branch = plan.value("branch").toString();
        const QString text =
            url.isEmpty()
                ? tr("Work out the plan in the leader's conversation. The leader commits it on "
                     "%1 and opens a pull request into %2. New tasks wait until you merge it; "
                     "tasks already running carry on.")
                      .arg(branch, integration)
                : tr("The plan's pull request is open. Review and merge it into %1: the leader "
                     "then splits it into tasks. Tasks already running carry on.")
                      .arg(integration);
        banner = new faifo::Banner(faifo::BannerTone::Info, tr("Planning with the leader"), text,
                                   column_);
        banner->setObjectName("teamPlanningBanner");
        if (online) {
            auto* end = banner->setAction(tr("End planning"));
            end->setObjectName("teamPlanningEnd");
            teams_->commands()->bind(end, commandKey("planning"), "banner");
            connect(end, &QAbstractButton::clicked, this, [this] {
                if (teams_->isAvailable())
                    send("planning", "banner", "team.update", {{"planning", false}});
            });
        }
    } else if (repository) {
        banner = new faifo::Banner(
            faifo::BannerTone::Info, tr("Planning"),
            tr("Plan the next work with the leader alone. The plan is a pull request into %1; "
               "tasks already running carry on.")
                .arg(integration),
            column_);
        banner->setObjectName("teamPlanningEntry");
        if (online) {
            auto* start = banner->setAction(tr("New planning"));
            start->setObjectName("teamPlanningStart");
            teams_->commands()->bind(start, commandKey("planning"), "banner");
            connect(start, &QAbstractButton::clicked, this, [this] {
                if (teams_->isAvailable())
                    send("planning", "banner", "team.update", {{"planning", true}});
            });
        }
    }
    if (banner)
        layout_->addWidget(banner);
    auto* status = new team_page::Text({}, column_);
    status->setObjectName("teamPlanningStatus");
    status->setVisible(false);
    teams_->commands()->bindStatus(status, commandKey("planning"));
    layout_->addWidget(status);

    auto* actions = new QWidget(column_);
    auto* flow = new team_page::Flow(actions, px(8), px(6));
    if (!url.isEmpty()) {
        auto* open = new faifo::Button(planning ? tr("Open plan PR") : tr("Open last plan PR"),
                                       faifo::ButtonVariant::Secondary, actions);
        open->setObjectName("teamPlanPullRequestOpen");
        connect(open, &QAbstractButton::clicked, this, [url] { QDesktopServices::openUrl(url); });
        flow->addWidget(open);
    }
    // The older Markdown plan stays readable.
    if (team.value("plan_revision").toInteger() > 0) {
        auto* earlier =
            new faifo::Button(tr("Earlier plan"), faifo::ButtonVariant::Secondary, actions);
        earlier->setObjectName("teamPlanDocumentOpen");
        earlier->setEnabled(online);
        const auto key = commandKey("plan-document-read");
        teams_->commands()->bind(earlier, key, "open");
        connect(earlier, &QAbstractButton::clicked, this, &TeamPage::openPlanDocument);
        flow->addWidget(earlier);
    }
    if (flow->count() > 0)
        layout_->addWidget(actions);
    else
        delete actions;
}

} // namespace faifocode
