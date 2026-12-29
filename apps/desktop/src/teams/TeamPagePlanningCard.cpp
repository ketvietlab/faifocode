// SPDX-License-Identifier: MPL-2.0
// The planning card of an engine with teams.planning_view/1
// (docs/decisions/2026-12-28-planning-view-v1.md): four steps and one "next step" line, drawn
// from what team.planning.overview answers. A closed round is one line.
#include "teams/TeamPage.h"

#include "FaifoBadge.h"
#include "FaifoButton.h"
#include "FaifoIcons.h"
#include "teams/TeamCommands.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamPlanningDependencyAdvice.h"
#include "teams/TeamPlanningHistory.h"
#include "teams/TeamPlanningParts.h"
#include "teams/TeamPlanningWorkflow.h"
#include "teams/TeamRepositorySettings.h"

#include <QDesktopServices>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

namespace faifocode {
namespace {

using team_page::px;
using team_page::Text;

// How the reviewer stands with the plan at its current head (teams.plan_review/1). Empty when
// nothing was asked, the user reads it alone, or the engine does not send it.
QString planReviewLine(const QJsonObject& team, const qint64 round) {
    const auto reviews = team.value(QStringLiteral("plan_reviews")).toArray();
    for (auto at = reviews.size() - 1; at >= 0; --at) {
        const auto review = reviews.at(at).toObject();
        if (review.value(QStringLiteral("number")).toInteger() != round ||
            review.value(QStringLiteral("superseded")).toBool())
            continue;
        const auto state = review.value(QStringLiteral("state")).toString();
        const auto head = review.value(QStringLiteral("head_commit")).toString().left(12);
        if (state == QStringLiteral("queued"))
            return TeamPage::tr("Plan review: waiting for the reviewer (%1)").arg(head);
        if (state == QStringLiteral("reviewing"))
            return TeamPage::tr("Plan review: the reviewer is reading it (%1)").arg(head);
        if (state != QStringLiteral("reviewed"))
            return {};
        const int findings = review.value(QStringLiteral("findings")).toInt(-1);
        if (review.value(QStringLiteral("verdict")) == QStringLiteral("no_findings"))
            return TeamPage::tr("Plan review: no findings (%1)").arg(head);
        if (findings < 0)
            return TeamPage::tr("Plan review: has findings (%1)").arg(head);
        return TeamPage::tr("Plan review: %n finding(s) (%1)", nullptr, findings).arg(head);
    }
    return {};
}

QString leaderSession(const QJsonObject& team) {
    for (const auto& value : team.value(QStringLiteral("members")).toArray())
        if (value.toObject().value(QStringLiteral("role")) == QStringLiteral("leader"))
            return value.toObject().value(QStringLiteral("session_id")).toString();
    return {};
}

faifo::Button* cardButton(const QString& text, const QString& name, faifo::ButtonVariant variant,
                          QWidget* parent) {
    auto* button = new faifo::Button(text, variant, parent);
    button->setObjectName(name);
    button->setControlSize(faifo::ControlSize::Small);
    return button;
}

} // namespace

bool TeamPage::usesPlanningView(const QJsonObject& team) const {
    // A team that is planning with no round yet keeps the card that can end it.
    return teams_->planningViewSupported() &&
           team.value(QStringLiteral("planning_document_mode")).toBool() &&
           team.contains(QStringLiteral("planning_view")) &&
           (team.value(QStringLiteral("planning_view")).isObject() ||
            !team.value(QStringLiteral("planning")).toBool());
}

void TeamPage::buildPlanningCard(const QJsonObject& team) {
    const auto summary = team.value(QStringLiteral("planning_view")).toObject();
    auto* panel = new team_page::Panel(column_);
    panel->setObjectName(QStringLiteral("teamPlanningCard"));
    auto* body = new QVBoxLayout(panel);
    body->setContentsMargins(px(18), px(16), px(18), px(16));
    body->setSpacing(px(14));
    const bool online = teams_->isAvailable();
    const bool repository = !team.value(QStringLiteral("repository")).toString().isEmpty() &&
                            !team.value(QStringLiteral("integration_branch")).toString().isEmpty();
    const bool earlierPlan = team.value(QStringLiteral("plan_revision")).toInteger() > 0;

    if (summary.isEmpty()) {
        const bool canStart =
            online && repository && !team.value(QStringLiteral("planning")).toBool();
        if (!canStart && !earlierPlan) {
            delete panel;
            return;
        }
        addPlanningLine(body, {}, tr("Planning"),
                        tr("Agree on the next work with the leader before new tasks start. "
                           "Running tasks carry on."),
                        canStart, false, team);
    } else {
        const auto round = summary.value(QStringLiteral("round")).toInteger();
        const bool current = planningView_.value(QStringLiteral("round")).toInteger() == round &&
                             !planningView_.isEmpty();
        if (current && (online || teams_->isReadOnly())) {
            if (team_planning::closed(planningView_.value(QStringLiteral("stage")).toString()))
                addClosedRound(body, team, planningView_);
            else
                addOpenRound(body, team, planningView_);
        } else if (!online || planningViewFailed_) {
            addPlanningUnavailable(body, online);
        } else {
            auto* head = new QWidget(panel);
            auto* line = new QHBoxLayout(head);
            line->setContentsMargins(0, 0, 0, 0);
            line->setSpacing(px(10));
            auto* title = new Text(tr("Planning"), head, Text::Fit::Elide);
            title->setType(17, QFont::DemiBold);
            line->addWidget(title);
            auto* badge = new faifo::Badge(tr("Loading"), faifo::BadgeTone::Neutral, head);
            badge->setObjectName(QStringLiteral("teamPlanningBadge"));
            badge->setAccessibleName(badge->text());
            line->addWidget(badge);
            line->addStretch(1);
            body->addWidget(head);
            auto* skeleton = new team_planning::Skeleton(panel);
            skeleton->setObjectName(QStringLiteral("teamPlanningLoading"));
            body->addWidget(skeleton);
        }
    }
    addActiveSddHandoffProgress(body, team);
    layout_->addWidget(panel);
    auto* status = new Text({}, column_);
    status->setObjectName(QStringLiteral("teamPlanningStatus"));
    status->setVisible(false);
    teams_->commands()->bindStatus(status, commandKey(QStringLiteral("planning")));
    layout_->addWidget(status);
    QTimer::singleShot(0, this, &TeamPage::readPlanningView);
}

void TeamPage::addPlanningUnavailable(QVBoxLayout* body, const bool online) {
    auto* line = new QWidget(body->parentWidget());
    line->setObjectName(QStringLiteral("teamPlanningUnavailable"));
    auto* row = new QBoxLayout(compact() ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, line);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(px(12));
    row->addWidget(
        team_planning::statusIcon(QStringLiteral("warning"), QStringLiteral("warning"), line), 0,
        Qt::AlignTop);
    auto* words = new QVBoxLayout;
    auto* title = new Text(tr("Planning details are not available"), line);
    title->setType(15, QFont::DemiBold);
    words->addWidget(title);
    auto* detail = new Text(
        online ? tr("FaifoCode could not read the plan. The plan itself is safe in Git.")
               : tr("FaifoCode is not connected to the engine. The plan itself is safe in Git."),
        line);
    detail->setType(13);
    detail->setTone(QStringLiteral("text-secondary"));
    words->addWidget(detail);
    row->addLayout(words, 1);
    auto* retry = cardButton(tr("Try again"), QStringLiteral("teamPlanningRetry"),
                             faifo::ButtonVariant::Secondary, line);
    connect(retry, &QAbstractButton::clicked, this, &TeamPage::retryPlanningView,
            Qt::QueuedConnection);
    row->addWidget(retry, 0, Qt::AlignLeft | Qt::AlignVCenter);
    body->addWidget(line);
}

// The one-line card: no plan yet, or a round that is closed.
void TeamPage::addPlanningLine(QVBoxLayout* body, const QJsonObject& view, const QString& title,
                               const QString& detail, const bool canStart, const bool history,
                               const QJsonObject& team) {
    auto* line = new QWidget(body->parentWidget());
    line->setObjectName(QStringLiteral("teamPlanningLine"));
    auto* row = new QBoxLayout(compact() ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, line);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(px(12));
    const auto stage = view.value(QStringLiteral("stage")).toString();
    if (!stage.isEmpty()) {
        const bool delivered = stage == QStringLiteral("delivered");
        row->addWidget(team_planning::statusIcon(
                           delivered ? QStringLiteral("ok") : QStringLiteral("dash"),
                           delivered ? QStringLiteral("positive") : QStringLiteral("text-muted"),
                           line),
                       0, Qt::AlignTop);
    }
    auto* words = new QVBoxLayout;
    auto* heading = new Text(title, line);
    heading->setObjectName(QStringLiteral("teamPlanningTitle"));
    heading->setType(15, QFont::DemiBold);
    words->addWidget(heading);
    if (!detail.isEmpty()) {
        auto* text = new Text(detail, line);
        text->setObjectName(QStringLiteral("teamPlanningDetail"));
        text->setType(13);
        text->setTone(QStringLiteral("text-secondary"));
        words->addWidget(text);
    }
    row->addLayout(words, 1);
    auto* actions = new QWidget(line);
    auto* flow = new team_page::Flow(actions, px(8), px(6));
    if (history) {
        auto* open = cardButton(stage == QStringLiteral("ended") ? tr("View round") : tr("History"),
                                QStringLiteral("teamPlanningHistoryOpen"),
                                faifo::ButtonVariant::Ghost, actions);
        connect(open, &QAbstractButton::clicked, this,
                [this] { team_planning::openHistory(this, teams_, teamId_); });
        flow->addWidget(open);
    }
    if (canStart) {
        auto* start = cardButton(tr("New planning"), QStringLiteral("teamPlanningStart"),
                                 faifo::ButtonVariant::Secondary, actions);
        teams_->commands()->bind(start, commandKey(QStringLiteral("planning")));
        connect(start, &QAbstractButton::clicked, this, &TeamPage::newPlanning);
        flow->addWidget(start);
    }
    if (team.value(QStringLiteral("plan_revision")).toInteger() > 0)
        flow->addWidget(earlierPlanButton(actions));
    if (flow->count() > 0)
        row->addWidget(actions, 0);
    else
        delete actions;
    body->addWidget(line);
}

void TeamPage::newPlanning() {
    if (!teams_->isAvailable())
        return;
    if (!teams_->planningSddSupported()) {
        send(QStringLiteral("planning"), {}, QStringLiteral("team.update"),
             {{QStringLiteral("planning"), true}});
        return;
    }
    team_planning::openNewPlanning(this, teams_, teamId_, commandKey(QStringLiteral("planning")));
}

// The older Markdown plan stays readable.
QWidget* TeamPage::earlierPlanButton(QWidget* parent) {
    auto* earlier = cardButton(tr("Earlier plan"), QStringLiteral("teamPlanDocumentOpen"),
                               faifo::ButtonVariant::Ghost, parent);
    earlier->setEnabled(teams_->isAvailable());
    teams_->commands()->bind(earlier, commandKey(QStringLiteral("plan-document-read")),
                             QStringLiteral("open"));
    connect(earlier, &QAbstractButton::clicked, this, &TeamPage::openPlanDocument);
    return earlier;
}

void TeamPage::addClosedRound(QVBoxLayout* body, const QJsonObject& team, const QJsonObject& view) {
    const bool online = teams_->isAvailable();
    const bool canStart = online && !team.value(QStringLiteral("planning")).toBool() &&
                          !team.value(QStringLiteral("repository")).toString().isEmpty() &&
                          !team.value(QStringLiteral("integration_branch")).toString().isEmpty();
    addPlanningLine(body, view, team_planning::closedTitle(view), team_planning::closedDetail(view),
                    canStart, true, team);
}

void TeamPage::addOpenRound(QVBoxLayout* body, const QJsonObject& team, const QJsonObject& view) {
    auto* panel = body->parentWidget();
    const auto stage = view.value(QStringLiteral("stage")).toString();
    const auto round = view.value(QStringLiteral("round")).toInteger();
    const auto url = team_planning::pullRequestUrl(
        view.value(QStringLiteral("pull_request")).toObject().value("url").toString());
    const auto openUrl = [url] { QDesktopServices::openUrl(url); };

    auto* head = new QWidget(panel);
    auto* headBox = new QVBoxLayout(head);
    headBox->setContentsMargins(0, 0, 0, 0);
    headBox->setSpacing(px(2));
    auto* top = new QWidget(head);
    auto* line = new QHBoxLayout(top);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(px(8));
    auto* title = new Text(tr("Planning"), top, Text::Fit::Elide);
    title->setType(17, QFont::DemiBold);
    line->addWidget(title);
    auto* badge = new faifo::Badge(team_planning::stageLabel(stage, view),
                                   team_planning::stageTone(stage), top);
    badge->setObjectName(QStringLiteral("teamPlanningBadge"));
    badge->setAccessibleName(badge->text());
    line->addWidget(badge);
    line->addStretch(1);
    auto* actions = new QWidget(compact() ? head : top);
    auto* flow = new team_page::Flow(actions, px(6), px(6));
    const bool planning = team.value(QStringLiteral("planning")).toBool();
    if (planning && teams_->isAvailable()) {
        auto* end = cardButton(tr("End planning"), QStringLiteral("teamPlanningEnd"),
                               faifo::ButtonVariant::Ghost, actions);
        teams_->commands()->bind(end, commandKey(QStringLiteral("planning")));
        connect(end, &QAbstractButton::clicked, this,
                [this, team] { confirmEndPullRequestPlanning(team, {}); });
        flow->addWidget(end);
        if (team.value("planning_repository_switch") == true) {
            auto* change = cardButton(tr("Change repository…"), "teamPlanningChangeRepository",
                                      faifo::ButtonVariant::Ghost, actions);
            connect(change, &QAbstractButton::clicked, this,
                    [this, team] { teamRepositorySettings(this, teams_, team); });
            flow->addWidget(change);
        }
    }
    const bool merged = stage == QStringLiteral("in_progress") || stage == QStringLiteral("gaps");
    if (merged && !url.isEmpty()) {
        auto* open = cardButton(tr("Open plan PR"), QStringLiteral("teamPlanningOpenPR"),
                                faifo::ButtonVariant::Ghost, actions);
        connect(open, &QAbstractButton::clicked, this, openUrl);
        flow->addWidget(open);
    }
    if (teams_->isAvailable()) {
        auto* history = cardButton(tr("History"), QStringLiteral("teamPlanningHistoryOpen"),
                                   faifo::ButtonVariant::Ghost, actions);
        connect(history, &QAbstractButton::clicked, this,
                [this] { team_planning::openHistory(this, teams_, teamId_); });
        flow->addWidget(history);
    }
    if (compact()) {
        headBox->addWidget(top);
    } else {
        actions->setMinimumWidth(actions->sizeHint().width());
        line->addWidget(actions);
        headBox->addWidget(top);
    }
    const auto feature = view.value(QStringLiteral("feature")).toString();
    auto* sub = new Text(feature.isEmpty() ? tr("Round %1").arg(round)
                                           : tr("Round %1 · %2").arg(round).arg(feature),
                         head);
    sub->setObjectName(QStringLiteral("teamPlanningRound"));
    sub->setType(13);
    sub->setTone(QStringLiteral("text-secondary"));
    headBox->addWidget(sub);
    if (compact())
        headBox->addWidget(actions);
    body->addWidget(head);

    auto* steps = new team_planning::Steps(team_planning::steps(view), panel);
    steps->setObjectName(QStringLiteral("teamPlanningSteps"));
    body->addSpacing(px(4));
    body->addWidget(steps);

    if (const auto review = planReviewLine(team, round); !review.isEmpty()) {
        auto* line = new Text(review, panel);
        line->setObjectName(QStringLiteral("teamPlanningReview"));
        line->setAccessibleName(review);
        line->setType(13);
        line->setTone(QStringLiteral("text-secondary"));
        body->addWidget(line);
    }

    const auto code =
        view.value(QStringLiteral("next")).toObject().value(QStringLiteral("code")).toString();
    // "none" asks nothing of anyone, and for "close_gaps" the badge and the steps already count
    // what is not proven.
    if (code != QStringLiteral("none") && code != QStringLiteral("close_gaps")) {
        const auto next = team_planning::nextLine(
            view, team.value(QStringLiteral("integration_branch")).toString());
        auto* callout = new team_planning::Callout(next.warning ? QStringLiteral("warning")
                                                   : next.owner ? QStringLiteral("owner")
                                                                : QStringLiteral("plain"),
                                                   panel);
        callout->setObjectName(QStringLiteral("teamPlanningNext"));
        auto* calloutBox = new QVBoxLayout(callout);
        calloutBox->setContentsMargins(px(14), px(12), px(14), px(12));
        calloutBox->setSpacing(px(10));
        auto* sentence = new QWidget(callout);
        auto* sentenceRow =
            new QBoxLayout(compact() ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, sentence);
        sentenceRow->setContentsMargins(0, 0, 0, 0);
        sentenceRow->setSpacing(px(12));
        auto* words = new QVBoxLayout;
        words->setSpacing(px(2));
        auto* nextTitle = new Text(next.title, sentence);
        nextTitle->setObjectName(QStringLiteral("teamPlanningNextTitle"));
        nextTitle->setType(14, QFont::DemiBold);
        words->addWidget(nextTitle);
        if (!next.detail.isEmpty()) {
            auto* detail = new Text(next.detail, sentence);
            detail->setObjectName(QStringLiteral("teamPlanningNextDetail"));
            detail->setType(13);
            detail->setTone(QStringLiteral("text-secondary"));
            words->addWidget(detail);
        }
        sentenceRow->addLayout(words, 1);

        const auto leader = leaderSession(team);
        auto* buttons = new QWidget(sentence);
        auto* buttonRow = new QHBoxLayout(buttons);
        buttonRow->setContentsMargins(0, 0, 0, 0);
        buttonRow->setSpacing(px(8));
        const auto conversation = [&] {
            if (leader.isEmpty())
                return;
            auto* open =
                cardButton(tr("Open conversation"), QStringLiteral("teamPlanningOpenConversation"),
                           faifo::ButtonVariant::Secondary, buttons);
            connect(open, &QAbstractButton::clicked, this,
                    [this, leader] { emit conversationRequested(leader); });
            buttonRow->addWidget(open);
        };
        if (code == QStringLiteral("review_plan") && !url.isEmpty()) {
            auto* open = cardButton(tr("Open plan PR"), QStringLiteral("teamPlanningOpenPR"),
                                    next.owner ? faifo::ButtonVariant::Primary
                                               : faifo::ButtonVariant::Secondary,
                                    buttons);
            connect(open, &QAbstractButton::clicked, this, openUrl);
            buttonRow->addWidget(open);
        } else if (code == QStringLiteral("check_pr_head")) {
            conversation();
            if (!url.isEmpty()) {
                auto* open = cardButton(tr("Open plan PR"), QStringLiteral("teamPlanningOpenPR"),
                                        faifo::ButtonVariant::Secondary, buttons);
                connect(open, &QAbstractButton::clicked, this, openUrl);
                buttonRow->addWidget(open);
            }
        } else if (code == QStringLiteral("complete_tasks")) {
            auto* show = cardButton(tr("Show on board"), QStringLiteral("teamPlanningShowBoard"),
                                    faifo::ButtonVariant::Secondary, buttons);
            connect(
                show, &QAbstractButton::clicked, this,
                [this, round] { showPlanRound(round, {}, -1); }, Qt::QueuedConnection);
            buttonRow->addWidget(show);
        } else {
            conversation();
        }
        if (buttonRow->count() > 0)
            sentenceRow->addWidget(buttons, 0,
                                   compact() ? Qt::AlignLeft : Qt::Alignment(Qt::AlignVCenter));
        else
            delete buttons;
        calloutBox->addWidget(sentence);

        body->addWidget(callout);
    }
    if (planning && stage != QStringLiteral("needs_check"))
        team_planning::readDependencyAdvice(body, teams_, teamId_, round,
                                            team.value("plan_sdd").toObject());
    addPlanningDocuments(body, view);
}

void TeamPage::addPlanningDocuments(QVBoxLayout* body, const QJsonObject& view) {
    if (view.value(QStringLiteral("documents")).toArray().isEmpty())
        return;
    auto* panel = body->parentWidget();
    const auto stage = view.value(QStringLiteral("stage")).toString();
    const auto round = view.value(QStringLiteral("round")).toInteger();
    const bool folds =
        stage != QStringLiteral("writing") && stage != QStringLiteral("needs_changes");
    const auto summary = team_planning::documentsSummary(view);
    const auto title = stage == QStringLiteral("needs_check") ? tr("Documents at the last check")
                       : summary.isEmpty() || !folds          ? tr("Documents")
                                                              : tr("Documents · %1").arg(summary);
    if (!folds) {
        auto* heading = new Text(title, panel);
        heading->setType(13, QFont::DemiBold);
        heading->setTone(QStringLiteral("text-secondary"));
        body->addWidget(heading);
        body->addWidget(team_planning::documentList(view, panel));
        return;
    }
    const bool open = planningDocumentsRound_ == round;
    auto* toggle = cardButton(title, QStringLiteral("teamPlanningDocumentsToggle"),
                              faifo::ButtonVariant::Ghost, panel);
    toggle->setIcon(faifo::Icons::icon(open ? u"chevron-down" : u"chevron-right"));
    toggle->setAccessibleName(open ? tr("Hide %1").arg(title) : tr("Show %1").arg(title));
    connect(
        toggle, &QAbstractButton::clicked, this,
        [this, open, round] {
            planningDocumentsRound_ = open ? 0 : round;
            rebuildSections({Section::Planning});
        },
        Qt::QueuedConnection);
    body->addWidget(toggle, 0, Qt::AlignLeft);
    if (open)
        body->addWidget(team_planning::documentList(view, panel));
}

} // namespace faifocode
