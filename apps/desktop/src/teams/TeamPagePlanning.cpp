#include "teams/TeamPage.h"

#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"

#include <QDesktopServices>
#include <QGridLayout>
#include <QJsonArray>
#include <QPointer>
#include <QResizeEvent>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;

class PlanningFacts final : public QWidget {
  public:
    explicit PlanningFacts(QWidget* parent) : QWidget(parent), grid_(new QGridLayout(this)) {
        setObjectName(QStringLiteral("teamPlanningFacts"));
        grid_->setContentsMargins(0, 0, 0, 0);
        grid_->setHorizontalSpacing(px(16));
        grid_->setVerticalSpacing(px(8));
    }

    void add(const QString& label, const QString& value, const QString& key, bool mono = false,
             bool wide = false) {
        auto* fact = new QWidget(this);
        auto* column = new QVBoxLayout(fact);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(px(2));
        auto* heading = new Text(label, fact);
        heading->setType(12);
        heading->setTone(QStringLiteral("text-secondary"));
        column->addWidget(heading);
        auto* content = new Text(value, fact);
        content->setType(13, QFont::Medium, mono);
        content->setObjectName(key);
        content->setAccessibleName(TeamPage::tr("%1: %2").arg(label, value));
        column->addWidget(content);
        facts_.append({fact, wide});
    }

    void fit(int width) {
        const int columns = width >= px(720) ? 3 : width >= px(420) ? 2 : 1;
        if (columns == columns_)
            return;
        columns_ = columns;
        setProperty("factColumns", columns);
        for (const auto& fact : facts_)
            grid_->removeWidget(fact.widget);
        for (int i = 0; i < 3; ++i)
            grid_->setColumnStretch(i, i < columns ? 1 : 0);
        int row = 0, column = 0;
        for (const auto& fact : facts_) {
            const int span = fact.wide && columns > 1 ? 2 : 1;
            if (column + span > columns) {
                ++row;
                column = 0;
            }
            grid_->addWidget(fact.widget, row, column, 1, span);
            column += span;
        }
    }

  protected:
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        fit(event->size().width());
    }

  private:
    struct Fact {
        QWidget* widget;
        bool wide;
    };
    QGridLayout* grid_;
    QList<Fact> facts_;
    int columns_{0};
};

QString stateLabel(const QString& state) {
    if (state == "empty")
        return TeamPage::tr("Waiting for a draft");
    if (state == "draft")
        return TeamPage::tr("Draft");
    if (state == "waiting_owner")
        return TeamPage::tr("Waiting for owner");
    if (state == "waiting_review")
        return TeamPage::tr("In independent review");
    if (state == "changes_requested")
        return TeamPage::tr("Changes requested");
    if (state == "approved")
        return TeamPage::tr("Approved");
    if (state == "merging")
        return TeamPage::tr("Merging and verifying");
    if (state == "merge_failed")
        return TeamPage::tr("Merge not verified");
    if (state == "merged")
        return TeamPage::tr("Merged");
    return TeamPage::tr("Planning status unavailable");
}

} // namespace

void TeamPage::sendPlanning(const QJsonObject& round, const QString& action, const QString& source,
                            QJsonObject payload) {
    const auto revision = round.value("revision").toInteger(-1);
    const auto id = round.value("id").toString();
    if (!teams_->isAvailable() || !teams_->planningSupported() || revision < 0 || id.isEmpty())
        return;
    payload.insert("round_id", id);
    payload.insert("expected_revision", revision);
    payload.insert("request_id", QUuid::createUuid().toString(QUuid::WithoutBraces));
    payload.insert("team_id", teamId_);
    const QPointer<TeamPage> alive(this);
    teams_->commands()->send(commandKey(QStringLiteral("planning-action")), source,
                             QStringLiteral("team.planning.") + action, payload,
                             [alive](const QJsonObject&, const QString& error) {
                                 if (alive && !error.isEmpty())
                                     alive->readUpdates();
                             });
}

void TeamPage::buildPlanningRound(const QJsonObject& team, const QJsonObject& round) {
    const QString state = round.value("state").toString();
    const auto mergeBlock = round.value("merge_block").toObject();
    const bool targetChanged = mergeBlock.value("code").toString() == "target_changed";
    const bool verificationInterrupted =
        state == "merging" && round.value("merge_recovery_available").toBool();
    const bool showTargetHold = targetChanged && (state != "merging" || verificationInterrupted);
    const bool canRequest = teams_->isAvailable() && teams_->planningSupported();
    const auto revision = round.value("revision").toInteger(-1);
    const auto roundId = round.value("id").toString();
    const QString revisionLabel = tr("Revision %1").arg(revision);
    const bool locked = round.value("scope_locked").toBool();
    const bool approved = round.value("review_approved").toBool();
    const auto hostState = mergeBlock.value("host_state").toString();
    const bool canRetry = canRequest && revision > 0 && approved && locked;
    const QJsonObject targetPrompt{{"id", roundId}, {"revision", revision}, {"block", mergeBlock}};
    if (!showTargetHold || deferredPlanningTarget_ != targetPrompt)
        deferredPlanningTarget_ = {};
    auto* panel = new team_page::Panel(column_);
    panel->setObjectName(QStringLiteral("teamPlanningRound"));
    auto* body = new QVBoxLayout(panel);
    body->setContentsMargins(px(16), px(14), px(16), px(14));
    body->setSpacing(px(10));
    auto* title = new Text(tr("Planning · Round %1").arg(round.value("number").toInteger()), panel);
    title->setObjectName(QStringLiteral("teamPlanningTitle"));
    title->setType(17, QFont::DemiBold);
    body->addWidget(title);
    auto* badge = new faifo::Badge(
        verificationInterrupted ? tr("Merge verification interrupted") : stateLabel(state),
        verificationInterrupted ? faifo::BadgeTone::Warning : faifo::BadgeTone::Info, panel);
    badge->setObjectName(QStringLiteral("teamPlanningState"));
    body->addWidget(badge, 0, Qt::AlignLeft);

    auto* facts = new PlanningFacts(panel);
    const QString unavailable = tr("Not available");
    facts->add(tr("Plan file"), round.value("path").toString(unavailable), "teamPlanningFile", true,
               true);
    facts->add(tr("Revision"), revision > 0 ? QString::number(revision) : tr("Not drafted"),
               "teamPlanningRevision");
    facts->add(tr("Planning branch"), round.value("branch").toString(unavailable),
               "teamPlanningBranch", true);
    const auto pr = round.value("pull_request").toString();
    const auto expected = targetChanged ? mergeBlock.value("expected_base").toString()
                                        : round.value("integration_branch").toString();
    const auto actual = mergeBlock.value("actual_base").toString();
    const auto prFact =
        targetChanged && !actual.isEmpty()
            ? tr("%1\nLast reported target: %2").arg(pr, actual)
            : (expected.isEmpty() ? pr : tr("%1\nPinned target: %2").arg(pr, expected));
    facts->add(tr("Plan PR"), pr.isEmpty() ? tr("Not opened") : prFact, "teamPlanningPR");
    const auto reviewer = round.value("reviewer").toString();
    const auto reviewerName = TeamDirectory::member(team, reviewer).value("name").toString();
    facts->add(tr("Reviewer"),
               reviewer.isEmpty()       ? tr("Not assigned")
               : reviewerName.isEmpty() ? reviewer
                                        : reviewerName,
               "teamPlanningReviewer");
    facts->add(tr("Worktree"),
               round.value("checkout_ready").toBool() ? tr("Registered by FaifoEngine")
                                                      : tr("Not registered yet"),
               "teamPlanningWorktree");
    facts->add(tr("Owner scope"), locked ? revisionLabel : tr("Not locked"),
               "teamPlanningOwnerScope");
    facts->add(tr("Reviewer approval"), approved ? revisionLabel : tr("Not yet approved"),
               "teamPlanningApproval");
    facts->fit(0);
    body->addWidget(facts);

    auto* actions = new QWidget(panel);
    auto* flow = new team_page::Flow(actions, px(8), px(6));
    const auto addAction = [&](const QString& label, const QString& name, auto callback) {
        auto* button = new faifo::Button(label, faifo::ButtonVariant::Secondary, actions);
        button->setObjectName(name);
        connect(button, &QAbstractButton::clicked, this, callback);
        flow->addWidget(button);
        return button;
    };
    if (state != "merged") {
        for (const auto& value : team.value("members").toArray()) {
            const auto member = value.toObject();
            if (member.value("role").toString() != "leader")
                continue;
            const auto session = member.value("session_id").toString();
            if (!session.isEmpty())
                addAction(tr("Open leader"), "teamPlanningOpenLeader",
                          [this, session] { emit conversationRequested(session); });
            break;
        }
    }
    if (canRequest) {
        if (!round.value("commit").toString().isEmpty())
            addAction(tr("Open plan"), "teamPlanningOpenArtifact",
                      [this, round] { openPlanningArtifact(round); });
        addAction(tr("Planning history"), "teamPlanningHistory", [this] { openPlanningHistory(); });
    }
    const QUrl prUrl(pr, QUrl::StrictMode);
    if (!targetChanged && prUrl.isValid() && prUrl.scheme() == "https" && !prUrl.host().isEmpty() &&
        prUrl.userInfo().isEmpty())
        addAction(tr("Open plan PR"), "teamPlanningOpenPR",
                  [prUrl] { QDesktopServices::openUrl(prUrl); });
    const auto command = commandKey(QStringLiteral("planning-action"));
    const auto ownerAction = [&](const QString& label, const QString& name, const QString& action,
                                 const QJsonObject& payload = {}) {
        auto* button = addAction(label, name, [this, round, action, name, payload] {
            sendPlanning(round, action, name, payload);
        });
        teams_->commands()->bind(button, command, name);
    };
    const auto impacts = round.value("impacts").toObject();
    const bool impactPending = std::any_of(impacts.begin(), impacts.end(), [](const auto& value) {
        return value.toString() == "pending";
    });
    if (canRequest && revision > 0) {
        if (state == "waiting_owner" && !locked && !impactPending)
            ownerAction(tr("Lock scope"), "teamPlanningLockScope", "scope", {{"approved", true}});
        if (locked && state != "merged" && state != "merging")
            ownerAction(tr("Withdraw scope"), "teamPlanningWithdrawScope", "scope",
                        {{"approved", false}});
        if (approved && mergeBlock.isEmpty()) {
            if (state == "approved" && team.value("merge_policy").toString() == "user")
                ownerAction(tr("Merge approved plan"), "teamPlanningMerge", "merge");
            if (state == "merge_failed")
                ownerAction(tr("Retry merge"), "teamPlanningMerge", "merge");
        }
        if (verificationInterrupted && canRetry && mergeBlock.isEmpty())
            ownerAction(tr("Check merge again"), "teamPlanningRetryVerification", "merge");
    }
    QStringList continuing;
    QStringList held;
    QStringList linked;
    for (const auto& entry : round.value("continuing_tasks").toArray())
        continuing.append(entry.toString());
    for (const auto& entry : team.value("tasks").toArray()) {
        const auto task = entry.toObject();
        const auto id = task.value("id").toString();
        if (state != "merged" && round.contains("continuing_tasks") && !continuing.contains(id) &&
            task.value("state").toString() != "done")
            held.append(id);
        if (task.value("planning_round_id").toString() == roundId &&
            task.value("planning_revision").toInteger(-1) == revision)
            linked.append(id);
    }
    if (state != "merged") {
        if (!continuing.isEmpty())
            body->addWidget(
                new Text(tr("Existing scope continues: %1").arg(continuing.join(", ")), panel));
        if (!held.isEmpty())
            body->addWidget(new Text(tr("Waiting for Planning: %1").arg(held.join(", ")), panel));
    } else if (!linked.isEmpty()) {
        body->addWidget(new Text(tr("Tasks linked to this plan revision"), panel));
        for (const auto& task : linked)
            addAction(tr("Open %1").arg(task), "teamPlanningTask_" + task,
                      [this, task] { openTask(task); });
    } else if (state == "merged") {
        body->addWidget(new Text(
            tr("The leader can now publish tasks. No task starts from this merge."), panel));
    }
    if (const auto error = round.value("merge_error").toString();
        !targetChanged && !error.isEmpty())
        body->addWidget(new Text(error, panel));
    if (state == "waiting_owner" && canRequest && revision > 0) {
        for (auto it = impacts.constBegin(); it != impacts.constEnd(); ++it) {
            const auto id = it.key();
            if (it.value() != "pending")
                continue;
            body->addWidget(new Text(tr("%1 is already running. Decide whether the new plan may "
                                        "change its scope after merge.")
                                         .arg(id),
                                     panel));
            ownerAction(tr("Keep %1 scope").arg(id), "teamPlanningKeep_" + id, "impact",
                        {{"task_id", id}, {"decision", "keep"}});
            ownerAction(tr("Allow changes to %1").arg(id), "teamPlanningApply_" + id, "impact",
                        {{"task_id", id}, {"decision", "apply"}});
        }
    }
    if (!flow->isEmpty())
        body->addWidget(actions);
    else
        actions->hide();
    auto* status = new Text({}, panel);
    status->setObjectName(QStringLiteral("teamPlanningActionStatus"));
    status->setVisible(false);
    teams_->commands()->bindStatus(status, command);
    if (showTargetHold) {
        const auto reportedPr = mergeBlock.value("pull_request").toString();
        const auto hostCommit = mergeBlock.value("host_merge_commit").toString();
        const bool mergedElsewhere = hostState == "merged";
        const bool open = hostState == "open";
        const bool requested = mergeBlock.value("merge_requested").toBool();
        auto* details = new Text(tr("PR target changed\nPull request: %1\nExpected target: %2\n"
                                    "Host reported target: %3")
                                     .arg(reportedPr, expected, actual),
                                 panel);
        details->setObjectName(QStringLiteral("teamPlanningTargetChanged"));
        body->addWidget(details);
        auto* outcome = new Text(
            mergedElsewhere
                ? (hostCommit.isEmpty()
                       ? tr("The host reports a merge into the wrong branch. Planning is on hold.")
                       : tr("The host reports a merge into the wrong branch at %1. Planning is on "
                            "hold.")
                             .arg(hostCommit))
            : verificationInterrupted
                ? tr("The last verification was interrupted. The current merge result is unknown.")
            : requested ? tr("A merge request was sent, but the merge into the pinned target was "
                             "not verified.")
                        : tr("No merge request was sent. Planning is on hold."),
            panel);
        outcome->setObjectName(QStringLiteral("teamPlanningTargetOutcome"));
        body->addWidget(outcome);
        auto* recovery = new QWidget(panel);
        auto* recoveryFlow = new team_page::Flow(recovery, px(8), px(6));
        const auto button = [&](const QString& label, const QString& name) {
            auto* control = new faifo::Button(label, faifo::ButtonVariant::Secondary, recovery);
            control->setObjectName(name);
            recoveryFlow->addWidget(control);
            return control;
        };
        const QUrl url(reportedPr, QUrl::StrictMode);
        if (url.isValid() && url.scheme() == "https" && !url.host().isEmpty() &&
            url.userInfo().isEmpty()) {
            auto* restore =
                button(open ? tr("Open PR to restore target") : tr("Open PR to investigate"),
                       "teamPlanningRestoreTarget");
            connect(restore, &QAbstractButton::clicked, outcome, [url, outcome] {
                if (!QDesktopServices::openUrl(url))
                    outcome->setText(TeamPage::tr("The pull request could not be opened."));
            });
        }
        if (canRetry && ((verificationInterrupted && !mergedElsewhere) ||
                         (open && (state == "approved" || state == "merge_failed")))) {
            const auto name = verificationInterrupted
                                  ? QStringLiteral("teamPlanningRetryVerification")
                                  : QStringLiteral("teamPlanningRetryTarget");
            auto* retry = button(tr("Check target and retry"), name);
            teams_->commands()->bind(retry, command, name);
            connect(retry, &QAbstractButton::clicked, this,
                    [this, round, name] { sendPlanning(round, QStringLiteral("merge"), name); });
        }
        auto* wait = button(tr("Keep waiting"), "teamPlanningWaitForTarget");
        auto* resume =
            new faifo::Button(tr("Review target change"), faifo::ButtonVariant::Secondary, panel);
        resume->setObjectName(QStringLiteral("teamPlanningReviewTarget"));
        const bool deferred = deferredPlanningTarget_ == targetPrompt;
        recovery->setVisible(!deferred);
        resume->setVisible(deferred);
        connect(wait, &QAbstractButton::clicked, resume, [this, recovery, resume, targetPrompt] {
            deferredPlanningTarget_ = targetPrompt;
            recovery->hide();
            resume->show();
            resume->setFocus(Qt::OtherFocusReason);
        });
        connect(resume, &QAbstractButton::clicked, wait, [this, recovery, resume, wait] {
            deferredPlanningTarget_ = {};
            resume->hide();
            recovery->show();
            wait->setFocus(Qt::OtherFocusReason);
        });
        body->addWidget(recovery);
        body->addWidget(resume, 0, Qt::AlignLeft);
    }
    body->addWidget(status);
    body->addStretch(1);
    layout_->addWidget(panel, 0, Qt::AlignTop);
}

} // namespace faifocode
