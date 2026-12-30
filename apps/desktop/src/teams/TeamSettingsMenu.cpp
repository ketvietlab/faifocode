#include "teams/TeamSettingsMenu.h"

#include "FaifoIcons.h"
#include "FaifoStyle.h"
#include "TeamLanguage.h"
#include "teams/TeamCommands.h"
#include "teams/TeamContextLimits.h"
#include "teams/TeamContextSettings.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamLeaderUpdates.h"
#include "teams/TeamMenus.h"
#include "teams/TeamRefreshDialogs.h"
#include "teams/TeamRepositorySettings.h"
#include "teams/TeamReviewSettings.h"
#include "teams/TeamSharedRules.h"
#include "teams/TeamTurnBudget.h"

#include <QAction>
#include <QCoreApplication>
#include <QMenu>

namespace faifocode {
namespace team_language = remote::team_language;
namespace {

QString tr(const char* text) { return QCoreApplication::translate("TeamSettingsMenu", text); }

QAction* entry(QMenu& menu, const QString& text, QStringView icon, const char* name) {
    auto* action =
        icon.isEmpty() ? menu.addAction(text) : menu.addAction(faifo::Icons::icon(icon), text);
    action->setObjectName(QString::fromLatin1(name));
    return action;
}

} // namespace

TeamSettingsMenu::TeamSettingsMenu(QMenu& menu, TeamDirectory* teams, const QJsonObject& team)
    : teams_(teams), team_(team), teamId_(team.value(QStringLiteral("id")).toString()),
      userMerges_(team.value(QStringLiteral("merge_policy")).toString() == QStringLiteral("user")),
      paused_(team.value(QStringLiteral("paused")).toBool()),
      language_(team_language::orEnglish(team.value(QStringLiteral("language")).toString())) {
    create_ = entry(menu, tr("New team…"), u"users", "teamPageNewTeam");
    merges_ = entry(menu, userMerges_ ? tr("Let the leader merge tasks") : tr("Merge tasks myself"),
                    {}, "teamPageMergePolicy");
    pause_ = entry(menu, paused_ ? tr("Resume automatic turns") : tr("Pause automatic turns"), {},
                   "teamPagePause");
    budget_ = entry(menu, tr("Automatic turns…"), u"clock", "teamPageTurnBudget");
    // An older engine holds nothing for the leader.
    if (holdsLeaderUpdates(team)) {
        updates_ = entry(menu, tr("Leader updates…"), {}, "teamPageLeaderUpdates");
        faifo::Style::setDescription(updates_, leaderUpdatesSummary(team));
    }
    review_ = entry(menu, tr("Review…"), u"eye", "teamPageReview");
    context_ = entry(menu, tr("Context…"), u"layers", "teamPageContext");
    faifo::Style::setDescription(context_, team_context::summary(team));
    if (team.contains(QStringLiteral("shared_rules_revision")))
        rules_ = entry(menu, tr("Shared rules…"), {}, "teamPageSharedRules");
    // T-90: where the team works; started tasks keep theirs.
    repository_ = entry(menu, tr("Repository…"), u"folder", "teamPageRepositorySettings");
    // T-3: every member, or the ones left checked, moves to another provider.
    provider_ = entry(menu, tr("Change provider…"), u"sparkles", "teamPageChangeProvider");
    // T-23: another reviewer, at any team size, up to the most a team has.
    const int reviewers = TeamDirectory::count(team, QStringLiteral("reviewer"));
    reviewer_ = entry(menu,
                      reviewers == 1   ? tr("Add a second reviewer…")
                      : reviewers == 2 ? tr("Add a third reviewer…")
                                       : tr("Add a reviewer…"),
                      u"plus", "teamPageAddReviewer");
    reviewer_->setEnabled(reviewers < team_roles::maximumReviewers);
    // Content preference only; the interface always stays English.
    languages_ = menu.addMenu(tr("Content language"));
    languages_->setObjectName(QStringLiteral("teamPageLanguage"));
    for (const QString& code : team_language::supported()) {
        QAction* choice = languages_->addAction(team_language::nativeName(code));
        choice->setObjectName(QStringLiteral("teamPageLanguage_") + code);
        choice->setData(code);
        choice->setCheckable(true);
        choice->setChecked(code == language_);
    }
    menu.addSeparator();
    if (teams_ && teams_->refreshSupported()) {
        refresh_ = entry(menu, tr("Refresh team…"), u"refresh", "teamPageRefreshTeam");
        rounds_ = entry(menu, tr("Past rounds…"), u"archive", "teamPagePastRounds");
    }
    remove_ = entry(menu, tr("Delete team…"), u"trash", "teamPageDelete");
    remove_->setProperty(faifo::Style::kDangerProperty, true);
    // A change still on its way to the daemon is not offered again (TeamCommands).
    if (!teams_)
        return;
    TeamCommands* commands = teams_->commands();
    const auto key = [this](const char* what) {
        return TeamCommands::key(teamId_, QString::fromLatin1(what));
    };
    commands->bind(merges_, key("merge_policy"));
    commands->bind(pause_, key("paused"));
    commands->bind(budget_, key("turn_budget"));
    if (updates_)
        commands->bind(updates_, key("leader_updates"));
    commands->bind(review_, key("review"));
    commands->bind(context_, key("context"));
    commands->bind(repository_, key("repository"));
    commands->bind(provider_, key("provider"));
    commands->bind(remove_, key("delete"));
    if (refresh_)
        commands->bind(refresh_, key("refresh"));
    commands->bind(languages_->menuAction(), key("language"));
    // ADR 0144: a Linux machine that is away takes no change.
    if (teams_->isReadOnly()) {
        menu.setToolTipsVisible(true);
        for (QAction* action : {create_, merges_, pause_, budget_, review_, context_, repository_,
                                provider_, reviewer_, remove_, languages_->menuAction()}) {
            action->setEnabled(false);
            action->setToolTip(teams_->unavailableReason());
        }
        for (QAction* action : {updates_, refresh_, rounds_})
            if (action) {
                action->setEnabled(false);
                action->setToolTip(teams_->unavailableReason());
            }
    }
}

void TeamSettingsMenu::send(const QString& what, const QJsonObject& payload,
                            const QString& source) const {
    QJsonObject body = payload;
    body.insert(QStringLiteral("team_id"), teamId_);
    // A refusal shows in the key's status label, the one bound when the answer comes.
    teams_->commands()->send(TeamCommands::key(teamId_, what), source,
                             QStringLiteral("team.update"), body);
}

bool TeamSettingsMenu::run(QAction* chosen, QWidget* context, const Requests& requests) const {
    if (!chosen || !teams_)
        return false;
    const QString id = teamId_;
    const QJsonObject team = team_;
    TeamDirectory* teams = teams_;
    const auto later = [context](std::function<void()> action) {
        afterMenuCloses(context, std::move(action));
    };
    if (chosen == create_) {
        if (requests.newTeam)
            later([request = requests.newTeam,
                   repository = team.value(QStringLiteral("repository")).toString()] {
                request(repository);
            });
    } else if (chosen == merges_) {
        send(QStringLiteral("merge_policy"),
             {{QStringLiteral("merge_policy"),
               userMerges_ ? QStringLiteral("leader") : QStringLiteral("user")}});
    } else if (chosen == pause_) {
        send(QStringLiteral("paused"), {{QStringLiteral("paused"), !paused_}},
             QStringLiteral("menu"));
    } else if (chosen == budget_) {
        later([context, teams, team] { TeamTurnBudgetForm::present(context, teams, team); });
    } else if (chosen == updates_) {
        later([context, teams, team] { (void)teamLeaderUpdates(context, teams, team); });
    } else if (chosen == review_) {
        later([context, teams, team] { (void)teamReviewSettings(context, teams, team); });
    } else if (chosen == context_) {
        later([context, teams, team] { (void)teamContextSettings(context, teams, team); });
    } else if (chosen == rules_) {
        later([context, teams, team] { (void)teamSharedRules(context, teams, team); });
    } else if (chosen == repository_) {
        later([context, teams, team] { (void)teamRepositorySettings(context, teams, team); });
    } else if (chosen == provider_) {
        if (requests.changeProvider)
            later([request = requests.changeProvider, id] { request(id); });
    } else if (chosen == reviewer_) {
        if (requests.addReviewer)
            later([request = requests.addReviewer, id] { request(id); });
    } else if (chosen == refresh_) {
        later([context, teams, team] { (void)teamRefreshDialog(context, teams, team); });
    } else if (chosen == rounds_) {
        later([context, teams, team] { (void)teamPastRoundsDialog(context, teams, team); });
    } else if (chosen == remove_) {
        if (requests.deleteTeam)
            later([request = requests.deleteTeam, id] { request(id); });
    } else if (chosen->parent() == languages_) {
        if (chosen->data().toString() != language_)
            send(QStringLiteral("language"),
                 {{QStringLiteral("language"), chosen->data().toString()}});
    } else {
        return false;
    }
    return true;
}

} // namespace faifocode
