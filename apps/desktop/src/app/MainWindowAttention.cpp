// SPDX-License-Identifier: MPL-2.0
// Attention in this window: what the window reports to the app's Attention board, the page that
// lists the board, and opening an entry where it happened.
#include "app/MainWindow.h"

#include "DaemonClient.h"
#include "ThisMachine.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "app/WorkbenchHost.h"
#include "app/WorkspacePullRequestFeed.h"
#include "attention/AttentionBoard.h"
#include "attention/AttentionPage.h"
#include "git/GitChangesPanel.h"
#include "machine/MachineCatalog.h"
#include "machine/MachineComposition.h"
#include "machine/MachineWorkspaceView.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPage.h"
#include "terminal/TerminalPanel.h"
#include "workspace/ActivityBar.h"
#include "workspace/ExplorerPanel.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QPointer>
#include <QSplitter>
#include <QStatusBar>

#include <algorithm>
#include <utility>

namespace faifocode {

using attention::Board;

void MainWindow::setupAttention() {
    auto& board = Board::instance();
    connect(&board, &Board::changed, this, &MainWindow::presentAttention);
    // A click on the bell leaves a sidebar field being typed in alone; the page takes the
    // keyboard from everywhere else.
    connect(activityBar_, &ActivityBar::attentionRequested, this, [this] {
        if (!host_->isInFront(this))
            return;
        const QPointer<QLineEdit> typing = qobject_cast<QLineEdit*>(focusWidget());
        showAttention({}, {});
        if (typing && activityBar_->isAncestorOf(typing) && typing->isVisible())
            typing->setFocus();
    });
    connect(sidebarList(), &SidebarRepositoryList::attentionRequested, this,
            [this](const QString& repository, const QString& machineId) {
                // Over the Relay this list shows rows of the local workbench's catalog.
                if (!ownsSidebarId(machine_.id))
                    return;
                bringToFront();
                // In the shared window the list is the row's own section, whatever
                // conversation is open. A window without sections lists the picked machine.
                showAttention(sidebarInWindow_ ? machineId : sidebarMachineId(), repository);
            });
    // A Relay machine has no workbench of its own, so this computer's answers its rows.
    if (!machine_.isRemote())
        connect(activityBar_->sections(), &SidebarSections::listAdded, this,
                [this](SidebarRepositoryList* list) {
                    connect(list, &SidebarRepositoryList::attentionRequested, this,
                            [this](const QString& repository, const QString& machineId) {
                                if (!sectionViaRelay(machineId))
                                    return;
                                frontSidebarMachine(machineId);
                                bringToFront();
                                showAttention(machineId, repository);
                            });
                });
    presentAttention();
}

// While the window is still a window: withdrawing its rows changes the board, which it follows.
void MainWindow::leaveAttention() {
    auto& board = Board::instance();
    board.disconnect(this);
    board.forget(this);
}

// Attention marks what it lists as last known while the daemon is away or reads back.
void MainWindow::followAttentionSource() {
    connect(agentManager_->appServer(), &CodexAppServer::readyChanged, this,
            [this] { scheduleSidebarRefresh(); });
    connect(agentManager_, &AgentSessionManager::restoreStateChanged, this,
            [this] { scheduleSidebarRefresh(); });
}

QString MainWindow::sidebarMachineId() const {
    return machine_.isRemote() ? machine_.id : selectedMachineId_;
}

void MainWindow::presentAttention() {
    auto& board = Board::instance();
    activityBar_->setAttention(board.total().total());
}

// The rows of the window's own daemon: This Mac, or the Linux machine the window belongs to.
void MainWindow::publishAttention(const QVector<SidebarRepository>& repositories) {
    // An editor window that opened no conversations yet knows nothing to report.
    if (agentManager_ == nullptr)
        return;
    auto& board = Board::instance();
    const auto* server = agentManager_->appServer();
    const bool teamsKnown = teams_ == nullptr || !teams_->isStale();
    // Until every conversation is read back after a connection, the rows are not the machine's.
    if (server == nullptr || !server->isReady() || agentManager_->isRestoring() || !teamsKnown) {
        board.setOffline(this, machine_.id);
        return;
    }
    attention::Source source{.machineId = machine_.id,
                             .machineName =
                                 machine_.isRemote() ? machine_.name : remote::thisMachineName(),
                             .repositories = repositories};
    if (teams_ != nullptr && teams_->isAvailable())
        for (const QJsonObject& team : teams_->teams())
            source.teams.insert(team.value(QStringLiteral("id")).toString(), team);
    board.publish(
        this, source, [this](const Board::Destination& destination) { openAttention(destination); },
        attentionActions());
    // ADR 0144: pull requests are read by This Mac's daemon only.
    if (!machine_.isRemote())
        board.followPullRequests(accountDaemon());
}

// What the page can do on the window's own daemon. A conversation's question is answered as its
// card in the conversation is, a team decision as its team's page does.
Board::Actions MainWindow::attentionActions() {
    const auto outcome = [](Board::Done done) {
        return [done = std::move(done)](const QString& code, const QString& message) {
            done({code, message});
        };
    };
    Board::Actions actions;
    actions.answer = [this, outcome](const Board::Destination& destination,
                                     const attention::Reply& reply, Board::Done done) {
        const attention::Fact& fact = destination.fact;
        if (fact.kind == attention::Kind::Decision) {
            answerAttentionDecision(fact.teamId, fact.reference, reply.text, std::move(done));
            return;
        }
        const QVariantMap identity{
            {QStringLiteral("request_id"), fact.question.requestId},
            {QStringLiteral("revision"), fact.question.revision},
            {QStringLiteral("turn_sequence"), fact.question.turnSequence},
            {QStringLiteral("expected_context_revision"), fact.question.contextRevision}};
        agentManager_->answerOpenQuestion(destination.sessionId, identity, reply.id,
                                          outcome(std::move(done)));
    };
    actions.markDone = [this, outcome](const Board::Destination& destination, Board::Done done) {
        agentManager_->markSessionDone(destination.sessionId, outcome(std::move(done)));
    };
    actions.markRead = [this](const attention::Entry& entry) {
        agentManager_->markSessionSeen(entry.sessionId);
    };
    return actions;
}

void MainWindow::answerAttentionDecision(const QString& teamId, const QString& decisionId,
                                         const QString& answer, Board::Done done) {
    const bool listed = teams_ != nullptr && teams_->team(teamId).has_value();
    // The directory answers nothing for these, so nothing would ever come back.
    if (!listed || teams_->isAnswering(teamId, decisionId)) {
        done({QStringLiteral("stale_decision"), {}});
        return;
    }
    teams_->answerDecisions(
        teamId,
        {QJsonObject{{QStringLiteral("decision_id"), decisionId},
                     {QStringLiteral("answer"), answer}}},
        [decisionId, done = std::move(done)](const QJsonObject& result, const QString& error) {
            if (error.isEmpty() &&
                result.value(QStringLiteral("accepted")).toArray().contains(decisionId)) {
                done({});
                return;
            }
            const QJsonObject refused =
                result.value(QStringLiteral("rejected")).toArray().first().toObject();
            done({QStringLiteral("refused"),
                  error.isEmpty() ? refused.value(QStringLiteral("error_message")).toString()
                                  : error});
        });
}

// The machine picked in this window's sidebar that has no window of its own.
void MainWindow::publishPickedMachine(const QVector<SidebarRepository>& repositories) {
    auto& board = Board::instance();
    const bool remote = !machine_.isRemote() && selectedMachineId_ != QStringLiteral("local");
    if (attentionMachineId_ != (remote ? selectedMachineId_ : QString{})) {
        if (!attentionMachineId_.isEmpty())
            board.forget(this, attentionMachineId_);
        attentionMachineId_ = remote ? selectedMachineId_ : QString{};
    }
    if (!remote || machines_ == nullptr)
        return;
    const auto* catalog = machines_->catalog();
    if (catalog->machineId() != selectedMachineId_ ||
        catalog->state() != MachineCatalog::State::Connected || catalog->loading()) {
        board.setOffline(this, selectedMachineId_);
        return;
    }
    board.publish(this,
                  {.machineId = selectedMachineId_,
                   .machineName = activityBar_->sections()->machineName(selectedMachineId_),
                   .repositories = repositories},
                  [this](const Board::Destination& destination) { openAttention(destination); });
}

void MainWindow::showAttention(const QString& machineId, const QString& repository) {
    if (attentionPage_ == nullptr) {
        hideUtilityWorkspaces();
        setRemoteWorkspaceVisible(false);
        setAtlasWorkspaceVisible(false);
        setAgentWorkspaceVisible(false);
        setMachineWorkspaceVisible(false);
        attentionPage_ = new attention::Page(Board::instance(), workspaceSplit_);
        workspaceSplit_->addWidget(attentionPage_);
        workspaceSplit_->setStretchFactor(workspaceSplit_->indexOf(attentionPage_), 1);
        connect(attentionPage_, &attention::Page::openRequested, this,
                [this](const QString& entry, const QString& fact, const QString& session) {
                    if (!Board::instance().open(entry, fact, session, this))
                        statusBar()->showMessage(tr("That entry is no longer listed."), 5000);
                });
        connect(attentionPage_, &attention::Page::connectionsRequested, this,
                [this] { setRemoteWorkspaceVisible(true); });
        for (QWidget* other :
             {static_cast<QWidget*>(explorer_), static_cast<QWidget*>(gitChanges_),
              static_cast<QWidget*>(terminal_), static_cast<QWidget*>(agentDetailPane_)})
            if (other != nullptr)
                other->hide();
        editorSplit_->hide();
        attentionPage_->show();
        workspaceSplit_->show();
        mainSplit_->show();
        QList<int> sizes(workspaceSplit_->count(), 0);
        sizes[workspaceSplit_->indexOf(attentionPage_)] = qMax(800, workspaceSplit_->width());
        workspaceSplit_->setSizes(sizes);
        activityBar_->setAttentionShown(true);
    }
    attentionPage_->setFilter({.machineId = machineId, .repository = repository});
    attentionPage_->setFocus();
}

void MainWindow::hideAttention() {
    if (attentionPage_ == nullptr)
        return;
    attentionPage_->hide();
    attentionPage_->deleteLater();
    attentionPage_.clear();
    activityBar_->setAttentionShown(false);
}

void MainWindow::openAttention(const Board::Destination& destination) {
    // An entry of a machine with a workbench of its own opens there.
    if (machineRouter_ && destination.entry.machineId != machine_.id) {
        if (auto* target = machineRouter_(destination.entry.machineId)) {
            target->openAttention(destination);
            return;
        }
    }
    openAttentionSurface(destination);
    revealAttention(destination);
}

// The sidebar goes where the entry was opened: a team's own page is its branch, everything else
// the conversation.
void MainWindow::revealAttention(const Board::Destination& destination) {
    const attention::Entry& entry = destination.entry;
    const bool here = entry.machineId == machine_.id;
    // Another window took it when this one still lists another machine.
    if (!here && entry.machineId != selectedMachineId_)
        return;
    const auto kind = destination.fact.kind;
    if (here && kind == attention::Kind::Decision)
        activityBar_->reveal(entry.teamId, {}, machine_.id);
    else if (here && kind == attention::Kind::PullRequest && !destination.fact.teamId.isEmpty())
        activityBar_->reveal(destination.fact.teamId, {}, machine_.id);
    else
        activityBar_->reveal(entry.teamId, destination.sessionId, machine_.id);
}

// Each kind opens the surface that already handles it. Nothing here answers, retries or writes.
void MainWindow::openAttentionSurface(const Board::Destination& destination) {
    bringToFront();
    const attention::Entry& entry = destination.entry;
    const QString& session = destination.sessionId;
    if (!machine_.isRemote() && entry.machineId != selectedMachineId_) {
        selectMachine(entry.machineId);
    }
    if (entry.machineId != machine_.id) {
        setMachineWorkspaceVisible(true);
        if (machines_ != nullptr && machines_->shown() && !session.isEmpty())
            machines_->existingView()->openConversation(session);
        return;
    }
    if (destination.fact.kind == attention::Kind::Decision) {
        openTeam(entry.teamId);
        if (teamPage_ != nullptr && teamPage_->teamId() == entry.teamId)
            teamPage_->revealDecision(destination.fact.reference);
        return;
    }
    if (destination.fact.kind == attention::Kind::PullRequest) {
        // The team's page lists what its tasks recorded, whatever their owners have checked out
        // now. A pull request no team recorded is listed at its conversation's checkout.
        const QString& team = destination.fact.teamId;
        if (team.isEmpty()) {
            openTeamMember(session);
            const QString path =
                agentWorkspace_ != nullptr ? agentWorkspace_->activePath() : QString{};
            if (conversationSessionId(path, agentManager_->activeConversationId(path)) != session)
                return;
            openAgentPullRequestsTab();
        } else {
            openTeam(team);
            if (teamPage_ == nullptr || teamPage_->teamId() != team)
                return;
            teamPage_->openPullRequests();
        }
        // Set last: opening passes through other scopes.
        attentionPullRequest_ = destination.fact.reference;
        attentionPullRequestScope_ = team.isEmpty() ? QStringLiteral("conversation:") + session
                                                    : QStringLiteral("team:") + team;
        // The rows kept from an earlier visit may have it; what they lack is asked again.
        if (attentionPullRequestRow() != nullptr)
            settleAttentionPullRequest();
        else if (pullRequestFeed_ != nullptr)
            pullRequestFeed_->refresh();
        return;
    }
    if (session.isEmpty()) {
        openTeam(entry.teamId);
        return;
    }
    openTeamMember(session);
}

const WorkspacePullRequest* MainWindow::attentionPullRequestRow() const {
    if (pullRequestFeed_ == nullptr ||
        pullRequestFeed_->snapshot().scope != attentionPullRequestScope_)
        return nullptr;
    const auto& rows = pullRequestFeed_->snapshot().rows;
    const auto found =
        std::find_if(rows.cbegin(), rows.cend(), [this](const WorkspacePullRequest& request) {
            return attention::pullRequestKey(request) == attentionPullRequest_;
        });
    return found == rows.cend() ? nullptr : &*found;
}

void MainWindow::settleAttentionPullRequest() {
    if (attentionPullRequest_.isEmpty())
        return;
    const auto panes = findChildren<PullRequestsPane*>();
    const bool visible = std::any_of(panes.cbegin(), panes.cend(),
                                     [](const auto* pane) { return pane->isVisible(); });
    const auto* row = attentionPullRequestRow();
    if (!visible || pullRequestFeed_->snapshot().scope != attentionPullRequestScope_) {
        // The user went elsewhere before it was shown.
        attentionPullRequest_.clear();
    } else if (row != nullptr && std::any_of(panes.cbegin(), panes.cend(), [&](auto* pane) {
                   return pane->reveal(attentionPullRequestScope_, row->repository, row->number);
               })) {
        // Cleared first: the board's change comes back to this window.
        Board::instance().pullRequestShown(std::exchange(attentionPullRequest_, {}));
    } else if (pullRequestFeed_->snapshot().freshness !=
               WorkspacePullRequests::Freshness::Loading) {
        // Listed later, it would no longer be what the user came to see: it stays unread.
        statusBar()->showMessage(tr("%1 is not among the pull requests listed here now.")
                                     .arg(std::exchange(attentionPullRequest_, {})),
                                 5000);
    }
}

bool MainWindow::attentionShown() const {
    return attentionPage_ != nullptr && !attentionPage_->isHidden();
}

} // namespace faifocode
