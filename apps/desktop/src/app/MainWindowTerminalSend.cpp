#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"

#include "DaemonClient.h"
#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/CodexAppServer.h"
#include "agent/ProviderDisplay.h"
#include "agent/TerminalAttachment.h"
#include "app/SpotlightDialog.h"
#include "terminal/TerminalPanel.h"

#include <QFileInfo>
#include <QStatusBar>

#include <memory>

// Send to Agent from a terminal (#606). The user picks a conversation, the text waits in its
// composer, and only the user's own Send gives it to the agent.
namespace faifocode {
namespace {

QVector<SpotlightEntry> conversationEntries(const AgentSessionManager& manager) {
    QVector<SpotlightEntry> entries;
    for (const QVariant& value : manager.numberedConversations()) {
        const QVariantMap conversation = value.toMap();
        const QString number = conversation.value(QStringLiteral("number")).toString();
        const QString path = conversation.value(QStringLiteral("path")).toString();
        QStringList facts{
            provider_display::name(conversation.value(QStringLiteral("provider")).toString())};
        if (conversation.value(QStringLiteral("running")).toBool())
            facts.append(MainWindow::tr("working"));
        facts.append(QFileInfo(path).fileName());
        SpotlightEntry entry;
        entry.id = number;
        entry.title = QStringLiteral("@agent/%1  %2")
                          .arg(number, conversation.value(QStringLiteral("title")).toString());
        entry.subtitle = facts.join(QStringLiteral(" · "));
        entry.category = MainWindow::tr("Attach to a conversation · you press Send there");
        entry.kind = QStringLiteral("conversation");
        entry.searchText = QStringLiteral("#%1 %2").arg(number, path);
        entries.append(entry);
    }
    return entries;
}

} // namespace

void MainWindow::offerTerminalText(TerminalPanel* terminal) {
    terminal->setCommandActions({{tr("Send to Agent…"), [this](const TerminalCommandBlock& block) {
                                      pickConversationForTerminalText(
                                          terminal_attachment::fromBlock(block));
                                  }}});
    terminal->setSelectionActions(
        {{tr("Send Selection to Agent…"), [this](const TerminalSelection& selection) {
              pickConversationForTerminalText(terminal_attachment::fromSelection(selection));
          }}});
}

void MainWindow::pickConversationForTerminalText(const terminal_attachment::Content& content) {
    ensureAgentSessions();
    auto* picker = new SpotlightDialog(host_->dialogParent());
    picker->setObjectName(QStringLiteral("sendToAgentPicker"));
    picker->setWindowTitle(tr("Send to Agent"));
    picker->setAttribute(Qt::WA_DeleteOnClose);
    // A list that is on screen keeps its order: it must not move under the pointer.
    const auto filled = std::make_shared<bool>(false);
    const auto* server = agentManager_->appServer();
    const auto fill = [this, picker, filled, server] {
        if (*filled)
            return;
        const QVector<SpotlightEntry> entries = conversationEntries(*agentManager_);
        const bool loading =
            agentManager_->isRestoring() || (server != nullptr && server->isRestoring());
        *filled = !entries.isEmpty() && !loading;
        const QString placeholder = tr("Send to which conversation?");
        if (!entries.isEmpty())
            picker->setTexts(placeholder, tr("No matching conversations"),
                             tr("Search by number, title or folder."));
        else if (machineIsOffline())
            picker->setTexts(placeholder, tr("%1 is not connected.").arg(machine_.name),
                             tr("Its conversations appear here once it is connected again."));
        else if (loading)
            picker->setTexts(placeholder, tr("Loading conversations…"), {});
        else
            picker->setTexts(placeholder, tr("No conversations yet"),
                             tr("Start one in Agent, then choose Send to Agent again."));
        picker->setEntries(entries);
    };
    fill();
    // Queued: the server can say that it is done while it still names one conversation after
    // another, and a list filled then would keep only the first.
    connect(agentManager_, &AgentSessionManager::conversationsChanged, picker, fill,
            Qt::QueuedConnection);
    connect(agentManager_, &AgentSessionManager::restoreStateChanged, picker, fill,
            Qt::QueuedConnection);
    if (server != nullptr)
        connect(server, &CodexAppServer::restoreStateChanged, picker, fill, Qt::QueuedConnection);
    if (machine_.daemon)
        connect(machine_.daemon, &remote::DaemonClient::readyChanged, picker, fill,
                Qt::QueuedConnection);
    connect(picker, &SpotlightDialog::entryActivated, this,
            [this, content](const QString& number) { attachTerminalText(number, content); });
    picker->show();
}

void MainWindow::attachTerminalText(const QString& number,
                                    const terminal_attachment::Content& content) {
    // Looked up again: the conversation may have closed while the list was open.
    QString path;
    QString id;
    for (const QString& each : agentManager_->conversationPaths()) {
        for (const QVariant& value : agentManager_->conversations(each)) {
            const QVariantMap conversation = value.toMap();
            if (conversation.value(QStringLiteral("number")).toString() == number) {
                path = each;
                id = conversation.value(QStringLiteral("id")).toString();
            }
        }
    }
    if (id.isEmpty()) {
        statusBar()->showMessage(
            tr("@agent/%1 is no longer open, so nothing was attached.").arg(number), 5000);
        return;
    }
    if (const QString error = agentWorkspace_->attachTerminalText(path, id, content);
        !error.isEmpty()) {
        statusBar()->showMessage(error, 5000);
        return;
    }
    if (selectedMachineId_ != QStringLiteral("local"))
        selectMachine(QStringLiteral("local"));
    openSidebarConversation(path, id);
    agentWorkspace_->focusPrompt();
    if (machineIsOffline())
        statusBar()->showMessage(
            tr("%1 is not connected. The text is in the message to @agent/%2, not sent.")
                .arg(machine_.name, number),
            6000);
}

bool MainWindow::machineIsOffline() const {
    return machine_.isRemote() && (!machine_.daemon || !machine_.daemon->isReady());
}

} // namespace faifocode
