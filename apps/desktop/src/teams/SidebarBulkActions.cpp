#include "teams/SidebarBulkActions.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoToggle.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <QLabel>
#include <QSet>
#include <QVBoxLayout>

namespace faifocode {

namespace {

QString tr(const char* text) { return QCoreApplication::translate("SidebarBulkActions", text); }

QString countText(const char* singular, const char* plural, int count) {
    return count == 1 ? tr(singular) : tr(plural).arg(count);
}

} // namespace

BulkSelection bulkSelection(const QVariantList& selected, const QList<QJsonObject>& teams,
                            const QHash<QString, QVariantList>& conversationsByPath) {
    QHash<QString, QPair<QString, QVariantMap>> bySession;
    QHash<QString, bool> runningById;
    for (auto it = conversationsByPath.cbegin(); it != conversationsByPath.cend(); ++it)
        for (const QVariant& value : it.value()) {
            const QVariantMap conversation = value.toMap();
            const QString session = conversation.value(QStringLiteral("sessionId")).toString();
            if (!session.isEmpty())
                bySession.insert(session, {it.key(), conversation});
            runningById.insert(conversation.value(QStringLiteral("id")).toString(),
                               conversation.value(QStringLiteral("running")).toBool());
        }
    BulkSelection result;
    QSet<QString> inTeams;
    for (const QJsonObject& team : teams) {
        BulkTeam bulk{.id = team.value(QStringLiteral("id")).toString(),
                      .name = team.value(QStringLiteral("name")).toString(),
                      .repository = team.value(QStringLiteral("repository")).toString(),
                      .members = {},
                      .taskWorktrees = {}};
        for (const QJsonValue& value : team.value(QStringLiteral("members")).toArray()) {
            const QJsonObject member = value.toObject();
            const QString session = member.value(QStringLiteral("session_id")).toString();
            const auto found = bySession.find(session);
            if (session.isEmpty() || found == bySession.end())
                continue;
            const QString id = found->second.value(QStringLiteral("id")).toString();
            inTeams.insert(id);
            bulk.members.append({.path = found->first,
                                 .id = id,
                                 .sessionId = session,
                                 .role = member.value(QStringLiteral("role")).toString(),
                                 .running = runningById.value(id)});
        }
        for (const QJsonValue& value : team.value(QStringLiteral("tasks")).toArray()) {
            const QString worktree = value.toObject().value(QStringLiteral("worktree")).toString();
            if (!worktree.isEmpty() && !bulk.taskWorktrees.contains(worktree))
                bulk.taskWorktrees.append(worktree);
        }
        result.teams.append(bulk);
    }
    for (const QVariant& value : selected) {
        const QVariantMap row = value.toMap();
        const QString id = row.value(QStringLiteral("id")).toString();
        if (id.isEmpty() || inTeams.contains(id))
            continue;
        result.conversations.append({.path = row.value(QStringLiteral("path")).toString(),
                                     .id = id,
                                     .sessionId = row.value(QStringLiteral("sessionId")).toString(),
                                     .role = row.value(QStringLiteral("teamRole")).toString(),
                                     .running = runningById.value(id)});
    }
    return result;
}

BulkPlan bulkPlan(const BulkSelection& selection, const BulkAction action) {
    BulkPlan plan;
    const auto isLeader = [](const BulkConversation& conversation) {
        return conversation.role == QStringLiteral("leader");
    };
    for (const BulkConversation& conversation : selection.conversations) {
        if (action == BulkAction::Delete && isLeader(conversation)) {
            ++plan.leadersKept;
            continue;
        }
        (action == BulkAction::Delete ? plan.remove : plan.archive)
            .append({conversation.path, conversation.id});
        plan.running += conversation.running ? 1 : 0;
    }
    for (const BulkTeam& team : selection.teams) {
        if (action == BulkAction::Archive)
            plan.deletedTeams.append(team.id);
        for (const BulkConversation& member : team.members) {
            if (action == BulkAction::Delete && isLeader(member)) {
                ++plan.leadersKept;
                continue;
            }
            plan.remove.append({member.path, member.id});
            plan.running += member.running ? 1 : 0;
        }
    }
    return plan;
}

faifo::Dialog* bulkActionConfirmation(QWidget* anchor, const BulkAction action,
                                      const BulkPlan& plan, const bool onMachine) {
    const bool archive = action == BulkAction::Archive;
    const int teams = static_cast<int>(plan.deletedTeams.size());
    const int archived = static_cast<int>(plan.archive.size());
    const int removed = static_cast<int>(plan.remove.size());
    QStringList lines;
    if (archive) {
        if (archived > 0)
            lines << countText("1 conversation is archived. Restore it from Settings.",
                               "%1 conversations are archived. Restore them from Settings.",
                               archived);
        if (teams > 0)
            // team.delete on a machine removes the worktrees of done tasks only (ADR 0114 §10).
            lines << (onMachine
                          ? countText("1 team is deleted with its conversations, its leader's "
                                      "included, and the worktrees of its done tasks.",
                                      "%1 teams are deleted with their conversations, their "
                                      "leaders' included, and the worktrees of their done tasks.",
                                      teams)
                          : countText("1 team is deleted with its conversations, its leader's "
                                      "included, and its worktrees.",
                                      "%1 teams are deleted with their conversations, their "
                                      "leaders' included, and their worktrees.",
                                      teams))
                  << countText("This deletes 1 conversation and its history.",
                               "This deletes %1 conversations and their history.", removed)
                  << (onMachine
                          ? tr("Every other worktree stays on the machine: those of tasks that are "
                               "not done, the members' own, and any with uncommitted changes or "
                               "unpushed commits.")
                          : tr("A worktree with uncommitted changes or unpushed commits stays "
                               "unless you tick the box."));
    } else {
        lines << countText("1 conversation and its history are deleted.",
                           "%1 conversations and their history are deleted.", removed);
        if (plan.leadersKept > 0)
            lines << countText("A team leader stays: a leader leaves only with its team.",
                               "%1 team leaders stay: a leader leaves only with its team.",
                               plan.leadersKept);
    }
    const bool blocked = plan.running > 0;
    if (blocked)
        lines = {countText("1 of them is running. Stop it first.",
                           "%1 of them are running. Stop them first.", plan.running)};
    const int total = archived + removed;
    const QString title =
        archive
            ? (teams > 0 ? countText("Archive 1 item?", "Archive %1 items?", archived + teams)
                         : countText("Archive 1 conversation?", "Archive %1 conversations?", total))
            : countText("Delete 1 conversation?", "Delete %1 conversations?", total);
    auto* dialog = new faifo::Dialog(title, anchor);
    dialog->setObjectName(QStringLiteral("sidebarBulkActionDialog"));
    // The kit's dialog hides when it finishes; kept, it holds the window's buffers.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* body = new QWidget;
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* label = new QLabel(lines.join(QLatin1Char(' ')), body);
    label->setObjectName(QStringLiteral("sidebarBulkActionText"));
    label->setWordWrap(true);
    layout->addWidget(label);
    if (archive && teams > 0 && !blocked && !onMachine) {
        auto* force = new faifo::Checkbox(tr("Also delete worktrees with changes"), body);
        force->setObjectName(QStringLiteral("bulkForceWorktrees"));
        force->setWordWrap(true);
        layout->addWidget(force);
    }
    dialog->setBody(body);
    dialog->setCardWidth(420);
    auto* cancel = dialog->addButton(blocked ? tr("Close") : tr("Cancel"));
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    if (!blocked && total + teams > 0) {
        auto* accept =
            dialog->addButton(archive ? tr("Archive") : tr("Delete"), faifo::ButtonVariant::Danger);
        accept->setObjectName(QStringLiteral("sidebarBulkActionAccept"));
        QObject::connect(accept, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
    }
    return dialog;
}

bool discardsWorktreeChanges(const faifo::Dialog* dialog) {
    const auto* option =
        dialog == nullptr
            ? nullptr
            : dialog->findChild<QAbstractButton*>(QStringLiteral("bulkForceWorktrees"));
    return option != nullptr && option->isChecked();
}

} // namespace faifocode
