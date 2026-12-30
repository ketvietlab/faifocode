#include "LinkedWorktreeRemoval.h"
#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"

#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "app/AgentWorktreeDialog.h"
#include "app/ConversationMenu.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMenus.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoFieldRow.h"
#include "FaifoTextField.h"

#include <QClipboard>
#include <QCursor>
#include <QGuiApplication>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>

namespace faifocode {

void MainWindow::changeAgentConversationWorktree(const QString& path, const QString& id) {
    openSidebarConversation(path, id);
    if (agentWorkspace_ && agentManager_ && agentWorkspace_->activePath() == path &&
        agentManager_->activeConversationId(path) == id)
        agentWorkspace_->requestExecutionWorktree();
}

void MainWindow::renameAgentConversation(const QString& worktreePath,
                                         const QString& conversationId) {
    if (agentManager_ == nullptr || conversationId.isEmpty())
        return;
    for (const QVariant& value : agentManager_->conversations(worktreePath)) {
        const QVariantMap conversation = value.toMap();
        if (conversation.value(QStringLiteral("id")).toString() != conversationId)
            continue;
        // The mock's Rename conversation dialog: a Name field, then Cancel and Rename.
        auto* dialog = new faifo::Dialog(tr("Rename conversation"), host_->dialogParent());
        dialog->setObjectName(QStringLiteral("renameConversationDialog"));
        connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
        auto* field = new faifo::TextField;
        field->setObjectName(QStringLiteral("renameConversationField"));
        field->setAccessibleName(tr("Name"));
        field->setText(conversation.value(QStringLiteral("title")).toString());
        dialog->setBody(new faifo::FieldRow(tr("Name"), field));
        auto* cancel = dialog->addButton(tr("Cancel"), faifo::ButtonVariant::Ghost);
        auto* rename = dialog->addButton(tr("Rename"), faifo::ButtonVariant::Primary);
        connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
        connect(rename, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
        connect(field, &QLineEdit::returnPressed, dialog, &faifo::Dialog::accept);
        connect(
            dialog, &faifo::Dialog::accepted, this, [this, worktreePath, conversationId, field] {
                if (agentManager_ != nullptr)
                    agentManager_->renameConversation(worktreePath, conversationId, field->text());
            });
        dialog->open();
        field->selectAll();
        field->setFocus(Qt::OtherFocusReason);
        return;
    }
}

// Conversation actions take the conversation's own worktree: the sidebar lists conversations of
// every worktree and repository, not only the one open in this window.
void MainWindow::showAgentConversationContextMenu(const QString& worktreePath,
                                                  const QString& conversationId) {
    if (agentManager_ == nullptr || conversationId.isEmpty())
        return;
    const QString path = worktreePath;
    bool known = false;
    bool running = false;
    bool forkable = false;
    bool awaiting = false;
    QString number;
    QString executionPath = path;
    for (const QVariant& value : agentManager_->conversations(path)) {
        const QVariantMap conversation = value.toMap();
        if (conversation.value(QStringLiteral("id")).toString() != conversationId)
            continue;
        known = true;
        executionPath = conversation.value(QStringLiteral("executionPath"), path).toString();
        running = conversation.value(QStringLiteral("running")).toBool();
        forkable = conversation.value(QStringLiteral("forkable")).toBool();
        awaiting = conversation.value(QStringLiteral("awaitingReply")).toBool();
        number = conversation.value(QStringLiteral("number")).toString();
        break;
    }
    if (!known)
        return;

    QMenu menu(this);
    const QString reference = number.isEmpty() ? QString{} : QStringLiteral("@agent/") + number;
    const auto actions = addConversationMenuActions(menu, forkable, running, reference);
    // #125: a conversation waiting for you can be marked done without answering it.
    QAction* done = nullptr;
    if (awaiting) {
        done = new QAction(tr("Mark as done"), &menu);
        done->setObjectName(QStringLiteral("conversationMarkDoneAction"));
        menu.insertAction(menu.actions().value(0), done);
        menu.insertSeparator(menu.actions().value(1));
    }
    // ADR 0114 (#464): join a team of its repository, or leave its team.
    const QString sessionId = conversationSessionId(path, conversationId);
    if (teams_ != nullptr && teams_->isAvailable())
        addConversationTeamActions(menu, teams_->teams(sidebarRepositoryForPath(executionPath)),
                                   sessionId, teams_->leaderHandoverSupported());
    QAction* selected = menu.exec(QCursor::pos());
    if (handleConversationTeamAction(selected, sessionId))
        return;
    if (selected != nullptr && selected == done)
        agentManager_->markConversationDone(path, conversationId);
    else if (selected == actions.rename)
        renameAgentConversation(path, conversationId);
    else if (selected == actions.changeWorktree)
        changeAgentConversationWorktree(path, conversationId);
    else if (selected == actions.fork)
        forkAgentConversation(path, conversationId);
    else if (selected == actions.copyReference) {
        QGuiApplication::clipboard()->setText(reference);
        statusBar()->showMessage(tr("Copied %1").arg(reference), 3000);
    } else if (selected == actions.archive)
        archiveAgentConversation(path, conversationId);
    else if (selected == actions.remove)
        deleteAgentConversation(path, conversationId);
}

void MainWindow::forkAgentConversation(const QString& worktreePath, const QString& conversationId) {
    if (agentManager_ == nullptr || conversationId.isEmpty())
        return;
    statusBar()->showMessage(tr("Forking the conversation…"));
    agentManager_->forkConversation(worktreePath, conversationId);
}

void MainWindow::archiveAgentConversation(const QString& worktreePath,
                                          const QString& conversationId) {
    if (agentManager_ == nullptr || conversationId.isEmpty())
        return;
    if (!agentManager_->archiveConversation(worktreePath, conversationId)) {
        statusBar()->showMessage(QStringLiteral("The conversation could not be archived."), 5000);
        return;
    }
    statusBar()->showMessage(QStringLiteral("Conversation archived. Restore it from Settings."),
                             5000);
}

void MainWindow::deleteAgentConversation(const QString& worktreePath,
                                         const QString& conversationId) {
    if (agentManager_ == nullptr || conversationId.isEmpty())
        return;
    if (agentDialogOpen(host_->dialogParent(), QStringLiteral("conversationDeleteDialogCard")))
        return;
    const QString path = worktreePath;
    const QString id = conversationId;
    // ADR 0144: only the machine's daemon removes its worktrees, never git on This Mac.
    const QStringList owned = machine_.isRemote()
                                  ? QStringList{}
                                  : agentManager_->conversationOwnedWorktreePaths(path, id);
    QHash<QString, QString> identities;
    for (const auto& worktree : owned) {
        const auto identity = git::linkedWorktreeIdentity(worktree);
        if (!identity.isEmpty())
            identities.insert(worktree, identity);
    }
    const auto stillOwned = agentManager_->conversationOwnedWorktreePaths(path, id);
    QStringList linkedPaths;
    for (const auto& worktree : owned)
        if (identities.contains(worktree) && stillOwned.contains(worktree))
            linkedPaths.append(worktree);
    QString reference;
    for (const QVariant& value : agentManager_->conversations(path)) {
        const QVariantMap conversation = value.toMap();
        if (conversation.value(QStringLiteral("id")).toString() == id) {
            const QString number = conversation.value(QStringLiteral("number")).toString();
            if (!number.isEmpty())
                reference = QStringLiteral("@agent/") + number;
            break;
        }
    }
    auto* form = new AgentConversationDeleteDialog(linkedPaths, reference);
    connect(form, &AgentConversationDeleteDialog::archiveRequested, this,
            [this, path, id] { archiveAgentConversation(path, id); });
    connect(form->present(host_->dialogParent()), &faifo::Dialog::accepted, this,
            [this, form, path, id, linkedPaths, identities] {
                if (agentManager_ == nullptr || refuseWhileMachineAway())
                    return;
                clearPendingWorktreeDeletion();
                if (form->deleteLinkedWorktree()) {
                    if (linkedPaths.isEmpty()) {
                        ask([=, this] {
                            auto* notice = new QMessageBox(
                                QMessageBox::Warning, tr("Unable to delete worktree"),
                                tr("This conversation is not linked to a dedicated worktree."),
                                QMessageBox::Ok, host_->dialogParent());
                            notice->setObjectName(QStringLiteral("worktreeDeletionError"));
                            notice->setAttribute(Qt::WA_DeleteOnClose);
                            notice->open();
                        });
                        return;
                    }
                    pendingDeleteConversationPath_ = path;
                    pendingDeleteWorktreePaths_ = linkedPaths;
                    pendingDeleteWorktreeIdentities_ = identities;
                    pendingDeleteWorktreeRepository_ = primaryWorktreePath();
                }
                agentManager_->deleteConversation(path, id);
            });
}

} // namespace faifocode
