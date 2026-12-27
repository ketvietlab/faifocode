// SPDX-License-Identifier: MPL-2.0
// Planning by the leader's pull request
// (docs/decisions/2026-12-14-team-planning-by-pull-request.md): the owner opens planning, the
// leader commits the plan and opens its pull request, and the merge ends planning. Work already
// running carries on.
#include "teams/TeamPage.h"

#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoSelect.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamFieldGrid.h"
#include "teams/TeamPageParts.h"

#include <QDesktopServices>
#include <QDir>
#include <QJsonArray>
#include <QPointer>
#include <QRegularExpression>
#include <QUrl>
#include <QVBoxLayout>

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;
using Tr = TeamPage;

// Only a plain https link opens in the browser.
QUrl pullRequestUrl(const QString& text) {
    const QUrl url(text, QUrl::StrictMode);
    return url.isValid() && url.scheme() == QStringLiteral("https") && !url.host().isEmpty() &&
                   url.userInfo().isEmpty()
               ? url
               : QUrl{};
}

QString artifactStatus(const QJsonObject& artifact) {
    const auto presence = artifact.value("presence").toString();
    if (presence == "missing")
        return Tr::tr("Missing");
    if (presence == "unreadable")
        return Tr::tr("Unreadable");
    if (presence != "present")
        return Tr::tr("Not checked");
    if (artifact.value("blocked").toBool())
        return Tr::tr("Blocked");
    return artifact.value("valid").toBool() ? Tr::tr("Valid") : Tr::tr("Needs changes");
}

QString nextAction(const QJsonObject& record) {
    const auto state = record.value("state").toString();
    if (state == "undeclared")
        return Tr::tr("Ask the leader to declare a change.");
    if (state == "declared")
        return Tr::tr("Ask the leader to check the committed documents.");
    if (state == "invalid")
        return Tr::tr("Ask the leader to fix the reported issues, commit, and check again.");
    if (state == "checked")
        return Tr::tr("Review the checked revision in the Planning pull request.");
    if (state == "cancelled" || state == "ended_manually")
        return Tr::tr("Planning ended without approval.");
    return {};
}

QString approvalStatus(const QJsonObject& record) {
    if ((record.value("state") == "approved" || record.value("state") == "archived") &&
        !record.value("merge_commit").toString().isEmpty())
        return Tr::tr("Verified merge %1").arg(record.value("merge_commit").toString());
    if (record.value("state") == "cancelled" || record.value("state") == "ended_manually")
        return Tr::tr("Closed without approval");
    const auto problem = record.value("merge_problem").toString();
    return problem.isEmpty() ? Tr::tr("Awaiting a verified Planning merge")
                             : Tr::tr("Merge verification blocked (%1)").arg(problem);
}

bool hasVerifiedArchive(const QJsonObject& record, const QJsonObject& archive, const QUrl& pr) {
    const auto path = archive.value("path").toString();
    const auto merge = archive.value("merge_commit").toString();
    static const QRegularExpression commitId(
        QStringLiteral(R"(\A(?:[0-9a-f]{40}|[0-9a-f]{64})\z)"));
    static const QRegularExpression unsafePathCharacter(QStringLiteral(R"([[:cntrl:]:\\])"));
    return record.value("state") == "archived" && archive.value("state") == "archived" &&
           !archive.value("task_id").toString().trimmed().isEmpty() && !pr.isEmpty() &&
           commitId.match(merge).hasMatch() && !path.isEmpty() && !QDir::isAbsolutePath(path) &&
           QDir::cleanPath(path) == path && path != "." && path != ".." &&
           !path.startsWith("../") && !path.contains(unsafePathCharacter);
}

QString archiveStatus(const QJsonObject& archive, bool verified) {
    if (verified)
        return Tr::tr("Archived at %1").arg(archive.value("merge_commit").toString());
    const auto state = archive.value("state").toString();
    if (state == "pending")
        return Tr::tr("Pending");
    if (state == "in_progress")
        return Tr::tr("In progress");
    if (state == "conflict")
        return Tr::tr("Conflict");
    return Tr::tr("No archive record");
}

void renderSdd(QVBoxLayout* layout, QWidget* panel, const QJsonObject& record, qint64 revision) {
    const auto add = [layout, panel](const QString& text, const QString& name) {
        auto* value = new Text(text, panel);
        value->setObjectName(name);
        layout->addWidget(value);
    };
    add(Tr::tr("Revision %1").arg(revision), "teamSddRevision");
    const auto change = record.value("change_id").toString();
    if (!change.isEmpty())
        add(Tr::tr("Change: %1").arg(change), "teamSddChange");
    const auto validation = record.value("validation").toObject();
    add(Tr::tr("Proposal: %1").arg(artifactStatus(validation.value("proposal").toObject())),
        "teamSddProposal");
    add(Tr::tr("Specs: %1").arg(artifactStatus(validation.value("specs").toObject())),
        "teamSddSpecs");
    add(Tr::tr("Design: %1").arg(artifactStatus(validation.value("design").toObject())),
        "teamSddDesign");
    add(Tr::tr("Tasks document: %1").arg(artifactStatus(validation.value("tasks").toObject())),
        "teamSddTasks");
    for (const auto& entry : validation.value("diagnostics").toArray()) {
        const auto issue = entry.toObject();
        const auto path = issue.value("path").toString();
        const auto line = issue.value("line").toInt();
        const auto message = issue.value("message").toString();
        add(path.isEmpty() ? message
            : line > 0     ? Tr::tr("%1:%2 · %3").arg(path).arg(line).arg(message)
                           : Tr::tr("%1 · %2").arg(path, message),
            "teamSddDiagnostic");
    }
    const auto next = nextAction(record);
    if (!next.isEmpty())
        add(next, "teamSddNextAction");
    add(Tr::tr("Planning approval: %1").arg(approvalStatus(record)), "teamSddApproval");
    const auto archive = record.value("archive").toObject();
    const auto pr = pullRequestUrl(archive.value("pull_request").toString());
    const bool verified = hasVerifiedArchive(record, archive, pr);
    add(Tr::tr("Archive: %1").arg(archiveStatus(archive, verified)), "teamSddArchive");
    if (!verified)
        return;
    add(Tr::tr("Archive task: %1").arg(archive.value("task_id").toString()), "teamSddArchiveTask");
    add(archive.value("path").toString(), "teamSddArchivePath");
    auto* open =
        new faifo::Button(Tr::tr("Open archive PR"), faifo::ButtonVariant::Secondary, panel);
    open->setObjectName("teamSddArchivePR");
    QObject::connect(open, &QAbstractButton::clicked, panel,
                     [pr] { QDesktopServices::openUrl(pr); });
    layout->addWidget(open, 0, Qt::AlignLeft);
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
                if (!teams_->isAvailable())
                    return;
                if (!teams_->planningSddSupported()) {
                    send("planning", "banner", "team.update", {{"planning", true}});
                    return;
                }
                const auto current = teams_->team(teamId_);
                if (!current || current->value("planning").toBool())
                    return;
                auto* dialog = new faifo::Dialog(tr("New planning"), this);
                dialog->setObjectName("teamPlanningWorkflowDialog");
                connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
                auto* workflow = new faifo::Select;
                workflow->setObjectName("teamPlanningWorkflow");
                workflow->setAccessibleName(tr("Workflow for the next round"));
                workflow->addItem(tr("Standard"), "standard");
                workflow->addItem(tr("Spec-driven"), "spec_driven");
                if (current->value("planning_workflow_preference").toString() == "spec_driven")
                    workflow->setCurrentIndex(1);
                auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
                connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
                auto* open = dialog->addButton(tr("Start planning"), faifo::ButtonVariant::Primary);
                open->setObjectName("teamPlanningWorkflowSubmit");
                const auto key = commandKey("planning");
                teams_->commands()->bind(open, key);
                auto* status = new team_page::Text({}, dialog);
                status->setVisible(false);
                auto* body = new QWidget;
                auto* fields = new QVBoxLayout(body);
                fields->setContentsMargins(0, 0, 0, 0);
                fields->setSpacing(px(8));
                fields->addWidget(
                    new TeamField(tr("Workflow for the next round"), workflow, false));
                fields->addWidget(status);
                dialog->setBody(body);
                teams_->commands()->bindStatus(status, key);
                connect(open, &QAbstractButton::clicked, dialog, [this, dialog, key, workflow] {
                    if (!teams_->isAvailable() || !teams_->planningSddSupported()) {
                        dialog->reject();
                        return;
                    }
                    const QPointer<faifo::Dialog> alive(dialog);
                    teams_->commands()->send(
                        key, {}, "team.update",
                        {{"team_id", teamId_},
                         {"planning", true},
                         {"planning_workflow", workflow->currentData().toString()}},
                        [alive](const QJsonObject&, const QString& error) {
                            if (alive && error.isEmpty())
                                alive->accept();
                        });
                });
                dialog->open();
                workflow->setFocus();
            });
        }
    }
    if (banner)
        layout_->addWidget(banner);

    const auto sdd = team.value("plan_sdd").toObject();
    if (teams_->planningSddSupported()) {
        const auto number = plan.value("number").toInteger();
        if (number > 0) {
            auto* workflow =
                new Text(sdd.isEmpty() ? tr("Round %1 workflow: Standard").arg(number)
                                       : tr("Round %1 workflow: Spec-driven").arg(number),
                         column_);
            workflow->setObjectName("teamPlanningRoundWorkflow");
            layout_->addWidget(workflow);
        }
        if (number > 0 && !sdd.isEmpty()) {
            auto* panel = new QWidget(column_);
            panel->setObjectName("teamSddProgress");
            auto* details = new QVBoxLayout(panel);
            details->setContentsMargins(0, 0, 0, 0);
            details->setSpacing(px(6));
            layout_->addWidget(panel);
            auto* readStatus =
                new Text(online ? tr("Loading Spec-driven progress…")
                                : tr("Connect to the engine to read Spec-driven progress."),
                         panel);
            readStatus->setObjectName("teamSddReadStatus");
            details->addWidget(readStatus);
            const auto revision = sdd.value("revision").toInteger(-1);
            if (online && revision < 0)
                readStatus->setText(
                    tr("Spec-driven progress is unavailable. Refresh to try again."));
            if (online && revision >= 0) {
                teams_->request(
                    "team.planning.sdd.get",
                    {{"team_id", teamId_}, {"number", number}, {"expected_revision", revision}},
                    [live = QPointer<QWidget>(panel), details, readStatus, number,
                     revision](const QJsonObject& result, const QString& error) {
                        if (!live)
                            return;
                        const auto record = result.value("sdd").toObject();
                        if (!error.isEmpty() || !result.value("ok").toBool() || record.isEmpty() ||
                            record.value("number").toInteger(-1) != number ||
                            record.value("revision").toInteger(-1) != revision) {
                            readStatus->setText(Tr::tr(
                                "Spec-driven progress is unavailable. Refresh to try again."));
                            return;
                        }
                        readStatus->hide();
                        renderSdd(details, live, record, revision);
                    });
            }
        }
    }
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
