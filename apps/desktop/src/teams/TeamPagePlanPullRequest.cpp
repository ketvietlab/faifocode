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
#include "FaifoTextField.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDialogs.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamFieldGrid.h"
#include "teams/TeamPageParts.h"

#include <QDesktopServices>
#include <QDir>
#include <QJsonArray>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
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

QString artifactStatus(const QJsonObject& artifact, bool v2 = false) {
    const auto presence = artifact.value("presence").toString();
    if (v2 && artifact.value("blocked").toBool())
        return Tr::tr("Blocked");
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

bool hasCommitId(const QString& value) {
    static const QRegularExpression commitId(
        QStringLiteral(R"(\A(?:[0-9a-f]{40}|[0-9a-f]{64})\z)"));
    return commitId.match(value).hasMatch();
}

bool hasV2Approval(const QJsonObject& record) {
    return record.value("state") == "approved" &&
           hasCommitId(record.value("merge_commit").toString()) &&
           !pullRequestUrl(record.value("pull_request").toString()).isEmpty();
}

QString approvalStatus(const QJsonObject& record, bool v2) {
    if (v2 ? hasV2Approval(record)
           : (record.value("state") == "approved" || record.value("state") == "archived") &&
                 !record.value("merge_commit").toString().isEmpty())
        return Tr::tr("Verified merge %1").arg(record.value("merge_commit").toString());
    if (record.value("state") == "cancelled" || record.value("state") == "ended_manually")
        return Tr::tr("Closed without approval");
    const auto problem = record.value("merge_problem").toString();
    return problem.isEmpty() ? Tr::tr("Awaiting a verified Planning merge")
                             : Tr::tr("Merge verification blocked (%1)").arg(problem);
}

bool boundToApproval(const QJsonObject& record, const QJsonObject& projection) {
    return hasV2Approval(record) && projection.value("revision") == record.value("revision") &&
           projection.value("planning_merge") == record.value("merge_commit");
}

QString convergenceReason(const QJsonValue& reason) {
    if (reason == "criteria_unmet")
        return Tr::tr("Some acceptance criteria are still unmet.");
    if (reason == "merge_unverified" || reason == "merge_evidence_missing")
        return Tr::tr("Check the task's accepted head and merge evidence.");
    if (reason == "mapping_changed" || reason == "unexpected_mapping" ||
        reason == "manifest_incomplete")
        return Tr::tr("Reconcile the task with the approved Planning documents.");
    return Tr::tr("Review this delivery evidence with the Team owner.");
}

bool hasVerifiedArchive(const QJsonObject& record, const QJsonObject& archive, const QUrl& pr) {
    const auto path = archive.value("path").toString();
    const auto merge = archive.value("merge_commit").toString();
    static const QRegularExpression unsafePathCharacter(QStringLiteral(R"([[:cntrl:]:\\])"));
    return record.value("state") == "archived" && archive.value("state") == "archived" &&
           !archive.value("task_id").toString().trimmed().isEmpty() && !pr.isEmpty() &&
           hasCommitId(merge) && !path.isEmpty() && !QDir::isAbsolutePath(path) &&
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

void renderSdd(QVBoxLayout* layout, QWidget* panel, const QJsonObject& record, bool v2) {
    const auto add = [layout, panel](const QString& text, const QString& name) {
        auto* value = new Text(text, panel);
        value->setObjectName(name);
        layout->addWidget(value);
    };
    const auto revision = record.value("revision").toInteger();
    add(v2 ? Tr::tr("Round %1 · Revision %2").arg(record.value("number").toInteger()).arg(revision)
           : Tr::tr("Revision %1").arg(revision),
        "teamSddRevision");
    const auto change = record.value(v2 ? "feature_id" : "change_id").toString();
    if (v2 && !change.isEmpty())
        add(Tr::tr("Feature: %1").arg(change), "teamSddChange");
    else if (!change.isEmpty())
        add(Tr::tr("Change: %1").arg(change), "teamSddChange");
    const auto validation = record.value("validation").toObject();
    const auto stage = [&](const QString& label, const char* key, const char* name) {
        add(label.arg(artifactStatus(validation.value(key).toObject(), v2)), name);
    };
    if (v2) {
        stage(Tr::tr("Constitution: %1"), "constitution", "teamSddConstitution");
        stage(Tr::tr("Project instructions: %1"), "agents", "teamSddAgents");
        stage(Tr::tr("Specify: %1"), "specify", "teamSddSpecify");
        stage(Tr::tr("Plan: %1"), "plan", "teamSddPlan");
        stage(Tr::tr("Checklist: %1"), "checklist", "teamSddChecklist");
        stage(Tr::tr("Tasks document: %1"), "tasks", "teamSddTasks");
        stage(Tr::tr("Analyze: %1"), "analyze", "teamSddAnalyze");
    } else {
        stage(Tr::tr("Proposal: %1"), "proposal", "teamSddProposal");
        stage(Tr::tr("Specs: %1"), "specs", "teamSddSpecs");
        stage(Tr::tr("Design: %1"), "design", "teamSddDesign");
        stage(Tr::tr("Tasks document: %1"), "tasks", "teamSddTasks");
    }
    for (const auto& entry : validation.value("diagnostics").toArray()) {
        const auto issue = entry.toObject();
        const auto path = issue.value("path").toString();
        const auto line = issue.value("line").toInt();
        auto message = issue.value(v2 ? "remedy" : "message").toString();
        const auto id = issue.value("id").toString();
        if (v2 && !id.isEmpty())
            message = Tr::tr("%1 · %2").arg(id, message);
        add(path.isEmpty() ? message
            : line > 0     ? Tr::tr("%1:%2 · %3").arg(path).arg(line).arg(message)
                           : Tr::tr("%1 · %2").arg(path, message),
            "teamSddDiagnostic");
    }
    const auto next = v2 && record.value("state") == "undeclared"
                          ? Tr::tr("Ask the leader to declare the feature.")
                          : nextAction(record);
    if (!next.isEmpty())
        add(next, "teamSddNextAction");
    add(Tr::tr("Planning approval: %1").arg(approvalStatus(record, v2)), "teamSddApproval");
    if (v2) {
        const auto handoff = record.value("handoff").toObject();
        const auto convergence = record.value("convergence").toObject();
        const auto tasks = handoff.value("tasks").toObject();
        const bool dispatched = boundToApproval(record, handoff) && !tasks.isEmpty() &&
                                handoff.value("state") == "dispatched";
        const bool current = boundToApproval(record, convergence);
        const auto evidence = convergence.value("evidence").toArray();
        const auto gaps = convergence.value("gaps").toArray();
        QSet<QString> verifiedGroups;
        for (const auto& value : evidence) {
            const auto proof = value.toObject();
            const auto group = proof.value("deliverable").toString();
            const auto task = proof.value("task_id").toString();
            if (!task.isEmpty() && tasks.value(group) == task &&
                hasCommitId(proof.value("accepted_head").toString()) &&
                hasCommitId(proof.value("merge_commit").toString()) &&
                !pullRequestUrl(proof.value("pull_request").toString()).isEmpty() &&
                !proof.value("source_ids").toArray().isEmpty())
                verifiedGroups.insert(group);
        }
        const bool verified = dispatched && current && convergence.value("state") == "verified" &&
                              gaps.isEmpty() && convergence.value("waiting").toArray().isEmpty() &&
                              evidence.size() == tasks.size() &&
                              verifiedGroups.size() == tasks.size();
        add(dispatched              ? Tr::tr("Dispatch: Dispatched")
            : hasV2Approval(record) ? Tr::tr("Dispatch: Awaiting handoff evidence")
                                    : Tr::tr("Dispatch: Awaiting approval"),
            "teamSddDispatch");
        add(verified                                          ? Tr::tr("Convergence: Verified")
            : current && convergence.value("state") == "gaps" ? Tr::tr("Convergence: Gaps")
                                                              : Tr::tr("Convergence: Pending"),
            "teamSddConvergence");
        if (current) {
            for (const auto& value : gaps) {
                const auto gap = value.toObject();
                QStringList sources;
                for (const auto& source : gap.value("source_ids").toArray())
                    sources.append(source.toString());
                const auto group = gap.value("deliverable").toString();
                const auto label =
                    sources.isEmpty() ? group : Tr::tr("%1 (%2)").arg(group, sources.join(", "));
                add(Tr::tr("%1 · %2").arg(label, convergenceReason(gap.value("reason"))),
                    "teamSddConvergenceGap");
            }
            for (const auto& value : evidence) {
                const auto proof = value.toObject();
                if (verifiedGroups.contains(proof.value("deliverable").toString()))
                    add(Tr::tr("%1 · %2").arg(proof.value("task_id").toString(),
                                              proof.value("pull_request").toString()),
                        "teamSddConvergenceEvidence");
            }
        }
        return;
    }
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

QWidget* readSddProgress(QWidget* parent, TeamDirectory* teams, const QString& teamId,
                         qint64 number, qint64 revision, bool v2) {
    auto* panel = new QWidget(parent);
    panel->setObjectName("teamSddProgress");
    auto* details = new QVBoxLayout(panel);
    details->setContentsMargins(0, 0, 0, 0);
    details->setSpacing(px(6));
    auto* status = new Text(Tr::tr("Loading Spec-driven progress…"), panel);
    status->setObjectName("teamSddReadStatus");
    details->addWidget(status);
    if (!teams->isAvailable()) {
        status->setText(Tr::tr("Connect to the engine to read Spec-driven progress."));
        return panel;
    }
    if (revision < 0 && !v2) {
        status->setText(Tr::tr("Spec-driven progress is unavailable. Refresh to try again."));
        return panel;
    }
    QJsonObject request{{"team_id", teamId}, {"number", number}};
    if (revision >= 0)
        request.insert("expected_revision", revision);
    if (v2)
        request.insert("planning_sdd_version", 2);
    teams->request(
        "team.planning.sdd.get", request,
        [live = QPointer<QWidget>(panel), details, status, number, revision,
         v2](const QJsonObject& result, const QString& error) {
            if (!live)
                return;
            const auto record = result.value("sdd").toObject();
            const auto version = record.value("planning_sdd_version");
            const bool matchesVersion = v2 ? version == 2 : version.isUndefined() || version == 1;
            const auto actualRevision = record.value("revision").toInteger(-1);
            if (!error.isEmpty() || !result.value("ok").toBool() || !matchesVersion ||
                record.value("number").toInteger(-1) != number || actualRevision < 0 ||
                (revision >= 0 && actualRevision != revision)) {
                status->setText(v2 ? Tr::tr("This Spec Kit round or revision is unavailable. "
                                            "Check the numbers and try again.")
                                   : Tr::tr("Spec-driven progress is unavailable. "
                                            "Refresh to try again."));
                return;
            }
            status->hide();
            renderSdd(details, live, record, v2);
        });
    return panel;
}

void openSddHistory(QWidget* anchor, TeamDirectory* teams, const QString& teamId,
                    qint64 currentRound) {
    auto* dialog = new faifo::Dialog(Tr::tr("Spec Kit history"), anchor);
    dialog->setObjectName("teamSddHistoryDialog");
    auto* body = new QWidget;
    auto* fields = new QVBoxLayout(body);
    fields->setContentsMargins(0, 0, 0, 0);
    fields->setSpacing(px(8));
    fields->setAlignment(Qt::AlignTop);
    auto* round = new faifo::TextField;
    round->setObjectName("teamSddHistoryRound");
    if (currentRound > 0)
        round->setText(QString::number(currentRound));
    fields->addWidget(new TeamField(Tr::tr("Round number"), round, false));
    auto* revision = new faifo::TextField;
    revision->setObjectName("teamSddHistoryRevision");
    revision->setPlaceholderText(Tr::tr("Latest revision"));
    fields->addWidget(new TeamField(Tr::tr("Revision (optional)"), revision, false));
    auto* hint = new Text({}, body);
    hint->hide();
    fields->addWidget(hint);
    auto* close = dialog->addButton(Tr::tr("Close"), faifo::ButtonVariant::Ghost);
    auto* read = dialog->addButton(Tr::tr("Read progress"), faifo::ButtonVariant::Primary);
    read->setObjectName("teamSddHistoryRead");
    QObject::connect(close, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, [dialog](int) {
        // Invalidate outstanding reads as soon as the dialog closes.
        dialog->setBody(new QWidget);
        dialog->deleteLater();
    });
    QObject::connect(read, &QAbstractButton::clicked, dialog,
                     [teams, teamId, body, fields, round, revision, hint,
                      progress = QPointer<QWidget>()]() mutable {
                         delete progress.data();
                         bool roundOk = false;
                         bool revisionOk = false;
                         const auto number = round->text().toLongLong(&roundOk);
                         const auto expected = revision->text().toLongLong(&revisionOk);
                         const bool latest = revision->text().trimmed().isEmpty();
                         round->setInvalid(!roundOk || number <= 0);
                         revision->setInvalid(!latest && (!revisionOk || expected < 0));
                         if (round->isInvalid() || revision->isInvalid()) {
                             hint->setText(Tr::tr("Enter a positive round and a revision of zero "
                                                  "or greater, or leave the revision blank."));
                             hint->show();
                             return;
                         }
                         hint->hide();
                         progress = readSddProgress(body, teams, teamId, number,
                                                    latest ? -1 : expected, true);
                         fields->addWidget(progress);
                     });
    auto* scroll = team_dialogs::scrolling(body, anchor);
    dialog->setBody(scroll);
    dialog->setCardHeight(520);
    dialog->open();
    round->setFocus();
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
                    QJsonObject payload{{"team_id", teamId_}, {"planning", true}};
                    teams_->addPlanningWorkflow(payload, workflow->currentData().toString());
                    teams_->commands()->send(key, {}, "team.update", payload,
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
        const auto version = sdd.value("planning_sdd_version");
        const bool v2 = version == 2;
        if (number > 0) {
            auto* workflow =
                new Text(sdd.isEmpty() ? tr("Round %1 workflow: Standard").arg(number)
                                       : tr("Round %1 workflow: Spec-driven").arg(number),
                         column_);
            workflow->setObjectName("teamPlanningRoundWorkflow");
            layout_->addWidget(workflow);
        }
        if (number > 0 && !sdd.isEmpty()) {
            const auto revision = sdd.value("revision").toInteger(-1);
            if ((v2 || version.isUndefined() || version == 1) && revision >= 0) {
                layout_->addWidget(readSddProgress(column_, teams_, teamId_, number, revision, v2));
            } else {
                auto* status = new Text(tr("Spec-driven progress is unavailable."), column_);
                status->setObjectName("teamSddReadStatus");
                layout_->addWidget(status);
            }
        }
        if (online && number > 0 && (v2 || teams_->planningSddV2Supported())) {
            auto* history =
                new faifo::Button(tr("Spec Kit history"), faifo::ButtonVariant::Secondary, column_);
            history->setObjectName("teamSddHistoryOpen");
            connect(history, &QAbstractButton::clicked, this,
                    [this, number] { openSddHistory(this, teams_, teamId_, number); });
            layout_->addWidget(history, 0, Qt::AlignLeft);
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
