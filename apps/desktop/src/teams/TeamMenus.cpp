#include "teams/TeamMenus.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoIcons.h"
#include "FaifoStyle.h"
#include "FaifoToggle.h"
#include "teams/TeamDeleteWorktrees.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamPageParts.h"
#include "teams/TeamWorktreeDialog.h"

#include <QAbstractButton>
#include <QAction>
#include <QCoreApplication>
#include <QJsonArray>
#include <QLabel>
#include <QMenu>
#include <QSet>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace faifocode {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("TeamMenus", text); }

QAction* entry(QMenu& menu, const QString& text, QStringView icon, const char* name) {
    auto* action = menu.addAction(faifo::Icons::icon(icon), text);
    action->setObjectName(QLatin1String(name));
    return action;
}

void refuse(QAction* action, const QString& reason) {
    action->setEnabled(reason.isEmpty());
    action->setProperty(faifo::Style::kDescriptionProperty, reason);
    action->setToolTip(reason);
}

QString name(const QJsonObject& team) { return team.value(QStringLiteral("name")).toString(); }

faifo::Dialog* confirmation(QWidget* anchor, const QString& title, const QString& text,
                            const QString& confirm, const char* objectName,
                            QWidget* option = nullptr,
                            const faifo::ButtonVariant variant = faifo::ButtonVariant::Danger) {
    auto* dialog = new faifo::Dialog(title, anchor);
    dialog->setObjectName(QLatin1String(objectName));
    // The kit's dialog hides when it finishes; kept, it holds the window's buffers.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* body = new QWidget;
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* label = new QLabel(text, body);
    label->setObjectName(QStringLiteral("teamConfirmationText"));
    label->setWordWrap(true);
    layout->addWidget(label);
    if (option != nullptr) {
        option->setParent(body);
        layout->addWidget(option);
    }
    dialog->setBody(body);
    dialog->setCardWidth(420);
    auto* cancel = dialog->addButton(tr("Cancel"));
    QObject::connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
    auto* accept = dialog->addButton(confirm, variant);
    accept->setObjectName(QStringLiteral("teamConfirmationAccept"));
    QObject::connect(accept, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
    return dialog;
}

// Disabled while one is under way; after one that failed it says why.
QAction* handOverEntry(QMenu& menu, const QJsonObject& team) {
    const QJsonObject handover = team.value(QStringLiteral("leader_handover")).toObject();
    const QString state = handover.value(QStringLiteral("state")).toString();
    // A refresh draft, failed or not, is finished or dropped in the refresh dialog.
    const bool underWay =
        TeamDirectory::leaderHandoverUnderWay(state) ||
        handover.value(QStringLiteral("source")) == QStringLiteral("refresh_draft");
    auto* action = entry(
        menu, underWay ? tr("Handing over to a new context…") : tr("Hand over to a new context…"),
        u"refresh", "handOverLeaderAction");
    action->setData(team.value(QStringLiteral("id")).toString());
    action->setEnabled(!underWay);
    if (!underWay && state == QStringLiteral("failed")) {
        menu.setToolTipsVisible(true);
        action->setToolTip(tr("The last handover did not finish: %1")
                               .arg(handover.value(QStringLiteral("error")).toString()));
    }
    return action;
}

// Names what a team deletion left behind, one paragraph each.
faifo::Dialog* keptDialog(QWidget* anchor, const QString& title, const QStringList& lines,
                          const char* objectName, const char* textName) {
    auto* dialog = new faifo::Dialog(title, anchor);
    dialog->setObjectName(QLatin1String(objectName));
    // The kit's dialog hides when it finishes; kept, it holds the window's buffers.
    QObject::connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
    auto* text = new QLabel(lines.join(QStringLiteral("\n\n")));
    text->setObjectName(QLatin1String(textName));
    text->setTextFormat(Qt::PlainText);
    text->setWordWrap(true);
    text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    dialog->setBody(text);
    dialog->setCardWidth(480);
    auto* close = dialog->addButton(tr("OK"), faifo::ButtonVariant::Primary);
    QObject::connect(close, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
    return dialog;
}

QString runningNote(const int running, const bool deleted) {
    if (running == 1)
        return deleted ? tr("1 is running and will be stopped first.")
                       : tr("1 is running and keeps running.");
    return (deleted ? tr("%1 are running and will be stopped first.")
                    : tr("%1 are running and keep running."))
        .arg(running);
}

// "Also delete its conversations", ticked unless it is locked, with the running note under it.
void addConversationsOption(QVBoxLayout* layout, const TeamMemberConversations& members,
                            const bool engineDeletes, const bool locked) {
    QWidget* parent = layout->parentWidget();
    const int count = static_cast<int>(members.conversations.size());
    auto* option = new faifo::Checkbox(
        count == 1 ? tr("Also delete its conversation and its history")
                   : tr("Also delete its %1 conversations and their history").arg(count),
        parent);
    option->setObjectName(QStringLiteral("teamDeleteConversations"));
    option->setWordWrap(true);
    option->setChecked(!locked);
    layout->addWidget(option);
    if (locked) {
        option->setEnabled(false);
        option->setToolTip(tr("Stop its running conversations first."));
        option->setText(option->text() + tr(" · stop its running conversations first"));
    }
    if (!engineDeletes || members.running == 0)
        return;
    auto* note = new team_page::Text(runningNote(members.running, true), parent);
    note->setObjectName(QStringLiteral("teamDeleteRunningNote"));
    note->setTone(QStringLiteral("text-muted"));
    note->setType(12);
    // Under the box's label rather than under its indicator.
    note->setContentsMargins(
        option->style()->pixelMetric(QStyle::PM_IndicatorWidth, nullptr, option) +
            option->style()->pixelMetric(QStyle::PM_CheckBoxLabelSpacing, nullptr, option),
        0, 0, 0);
    layout->addWidget(note);
    QObject::connect(option, &QAbstractButton::toggled, note,
                     [note, running = members.running](const bool deleted) {
                         note->setText(runningNote(running, deleted));
                     });
}

} // namespace

QString team_roles::label(const QString& role) {
    if (role == QStringLiteral("leader"))
        return tr("Leader");
    if (role == QStringLiteral("reviewer"))
        return tr("Reviewer");
    return tr("Developer");
}

QColor team_roles::color(const QString& role) {
    // The mock's role colours (Fixtures.roleColors).
    if (role == QStringLiteral("leader"))
        return QColor(0xb4, 0x43, 0x6c);
    if (role == QStringLiteral("reviewer"))
        return QColor(0x7c, 0x5c, 0xd6);
    return QColor(0x5b, 0x6b, 0x7f);
}

int team_roles::order(const QString& role) {
    if (role == QStringLiteral("leader"))
        return 0;
    if (role == QStringLiteral("reviewer"))
        return 2;
    return 1;
}

QString team_roles::fullReason(const QJsonObject& team) {
    // T-23: a full developer side still takes another reviewer, so only both sides full stop it.
    const bool full =
        TeamDirectory::count(team, QStringLiteral("developer")) >= maximumDevelopers &&
        TeamDirectory::count(team, QStringLiteral("reviewer")) >= maximumReviewers;
    return full ? tr("The team is full: at most ten developers and three reviewers.") : QString{};
}

QStringList team_states::all() {
    return {QStringLiteral("todo"),    QStringLiteral("in_progress"), QStringLiteral("in_review"),
            QStringLiteral("blocked"), QStringLiteral("ready"),       QStringLiteral("done")};
}

QString team_states::label(const QString& state) {
    if (state == QStringLiteral("todo"))
        return tr("To do");
    if (state == QStringLiteral("in_progress"))
        return tr("In progress");
    if (state == QStringLiteral("in_review"))
        return tr("In review");
    if (state == QStringLiteral("blocked"))
        return tr("Blocked");
    if (state == QStringLiteral("ready"))
        return tr("Ready to merge");
    if (state == QStringLiteral("done"))
        return tr("Done");
    return state;
}

TeamFolderMenuActions addTeamFolderMenuActions(QMenu& menu, const QJsonObject& team,
                                               const bool remove) {
    TeamFolderMenuActions actions;
    actions.open = entry(menu, tr("Open team"), u"users", "openTeamAction");
    actions.addMember = entry(menu, tr("Add member…"), u"plus", "addTeamMemberAction");
    refuse(actions.addMember, team_roles::fullReason(team));
    if (remove) {
        menu.addSeparator();
        actions.remove = entry(menu, tr("Delete team…"), u"trash", "deleteTeamAction");
        actions.remove->setProperty(faifo::Style::kDangerProperty, true);
    }
    for (QAction* action : {actions.open, actions.addMember, actions.remove})
        if (action)
            action->setData(team.value(QStringLiteral("id")).toString());
    return actions;
}

RepositoryAddMenuActions addRepositoryAddMenuActions(QMenu& menu, const QString& refusal) {
    const RepositoryAddMenuActions actions{
        .conversation =
            entry(menu, tr("New conversation"), u"plus", "newRepositoryConversationAction"),
        .team = entry(menu, tr("New team…"), u"users", "newTeamAction")};
    refuse(actions.team, refusal);
    return actions;
}

void afterMenuCloses(QObject* context, std::function<void()> action) {
    QTimer::singleShot(kMenuCloseMs, context, std::move(action));
}

QString joinRefusal(const QJsonObject& team, const QString& sessionId) {
    if (sessionId.isEmpty())
        return tr("Start the conversation before it joins a team.");
    if (!TeamDirectory::member(team, sessionId).isEmpty())
        return tr("Already on %1.").arg(name(team));
    if (TeamDirectory::count(team, QStringLiteral("developer")) >= team_roles::maximumDevelopers)
        return tr("%1 has ten developers.").arg(name(team));
    return {};
}

QString leaveRefusal(const QJsonObject& team, const QString& sessionId) {
    const QString role =
        TeamDirectory::member(team, sessionId).value(QStringLiteral("role")).toString();
    if (role == QStringLiteral("leader"))
        return tr("The leader leads the team. Delete the team instead.");
    // The last reviewer may leave: the leader reviews then.
    if (role == QStringLiteral("reviewer"))
        return {};
    if (TeamDirectory::count(team, QStringLiteral("developer")) <= 1)
        return tr("A team keeps at least one developer.");
    return {};
}

ConversationTeamActions addConversationTeamActions(QMenu& menu, const QList<QJsonObject>& teams,
                                                   const QString& sessionId, const bool handsOver) {
    ConversationTeamActions actions;
    if (teams.isEmpty())
        return actions;
    menu.addSeparator();
    for (const QJsonObject& team : teams) {
        if (TeamDirectory::member(team, sessionId).isEmpty())
            continue;
        actions.leave =
            entry(menu, tr("Remove from %1…").arg(name(team)), u"users", "leaveTeamAction");
        actions.leave->setData(team.value(QStringLiteral("id")).toString());
        refuse(actions.leave, leaveRefusal(team, sessionId));
        if (handsOver &&
            TeamDirectory::member(team, sessionId).value(QStringLiteral("role")).toString() ==
                QStringLiteral("leader"))
            actions.handOver = handOverEntry(menu, team);
        return actions;
    }
    for (const QJsonObject& team : teams) {
        auto* join = entry(menu, tr("Add to %1").arg(name(team)), u"users", "joinTeamAction");
        join->setData(team.value(QStringLiteral("id")).toString());
        refuse(join, joinRefusal(team, sessionId));
        actions.join.append(join);
    }
    return actions;
}

TeamMemberConversations
teamMemberConversations(const QJsonObject& team,
                        const QHash<QString, QVariantList>& conversationsByPath) {
    QSet<QString> members;
    for (const QJsonValue& member : team.value(QStringLiteral("members")).toArray())
        members.insert(member.toObject().value(QStringLiteral("session_id")).toString());
    members.remove(QString());
    TeamMemberConversations found;
    for (auto it = conversationsByPath.cbegin(); it != conversationsByPath.cend(); ++it)
        for (const QVariant& value : it.value()) {
            const QVariantMap conversation = value.toMap();
            if (!members.contains(conversation.value(QStringLiteral("sessionId")).toString()))
                continue;
            found.conversations.append(
                {it.key(), conversation.value(QStringLiteral("id")).toString()});
            if (conversation.value(QStringLiteral("running")).toBool())
                ++found.running;
        }
    return found;
}

faifo::Dialog* teamDeleteConfirmation(QWidget* anchor, const QJsonObject& team,
                                      const TeamMemberConversations& members,
                                      const bool engineDeletes, const bool choosesWorktrees) {
    auto* options = new QWidget;
    auto* layout = new QVBoxLayout(options);
    layout->setContentsMargins(0, 0, 0, 0);
    // An engine without teams.delete_conversations/1 cannot stop a conversation for this, and a
    // running one cannot be deleted on its own.
    const bool locked = !engineDeletes && members.running > 0;
    if (!members.conversations.isEmpty())
        addConversationsOption(layout, members, engineDeletes, locked);
    // T-10: on unless the user turns it off. The daemon removes only done tasks' worktrees
    // without changes or unpushed commits, and says which it kept.
    const QJsonArray tasks = team.value(QStringLiteral("tasks")).toArray();
    TeamDeleteWorktrees* worktrees = nullptr;
    if (choosesWorktrees) {
        worktrees = new TeamDeleteWorktrees(team, options);
        layout->addWidget(worktrees);
    } else if (std::ranges::any_of(tasks, [](const QJsonValue& task) {
                   return task.toObject().value(QStringLiteral("state")).toString() ==
                              QStringLiteral("done") &&
                          !task.toObject().value(QStringLiteral("worktree")).toString().isEmpty();
               })) {
        auto* option =
            new faifo::Checkbox(tr("Also remove the worktrees of its merged tasks"), options);
        option->setObjectName(QStringLiteral("teamDeleteWorktrees"));
        option->setWordWrap(true);
        option->setChecked(true);
        layout->addWidget(option);
    }
    if (layout->count() == 0) {
        delete options;
        options = nullptr;
    }
    QString text = tr("The team, its tasks and its decisions are deleted.");
    if (locked)
        text += QLatin1Char(' ') + tr("Its conversations and their history stay, back among the "
                                      "repository's conversations.");
    else if (!members.conversations.isEmpty() && !choosesWorktrees)
        // With the worktrees listed the ticked box says it, and the dialog stays short.
        text += QLatin1Char(' ') + tr("Its conversations and their history are deleted too; untick "
                                      "the box to keep them among the repository's conversations.");
    text +=
        QLatin1Char(' ') + (choosesWorktrees ? tr("This cannot be undone.")
                                             : tr("A worktree with uncommitted changes or unpushed "
                                                  "commits always stays."));
    auto* dialog = confirmation(anchor, tr("Delete %1?").arg(name(team)), text, tr("Delete team"),
                                "teamDeleteDialog", options);
    if (worktrees == nullptr)
        return dialog;
    dialog->setCardWidth(560);
    auto* accept = dialog->findChild<QAbstractButton*>(QStringLiteral("teamConfirmationAccept"));
    accept->setEnabled(false);
    QObject::connect(worktrees, &TeamDeleteWorktrees::changed, dialog, [dialog, accept, worktrees] {
        const auto count = worktrees->chosen().size();
        accept->setEnabled(!worktrees->loading());
        accept->setText(count == 0   ? tr("Delete team")
                        : count == 1 ? tr("Delete team and 1 worktree")
                                     : tr("Delete team and %1 worktrees").arg(count));
        // The card is as tall as what it holds now.
        QTimer::singleShot(0, dialog, [dialog] { dialog->setCardWidth(dialog->cardWidth()); });
    });
    if (auto* keeps =
            dialog->findChild<QAbstractButton*>(QStringLiteral("teamDeleteConversations"))) {
        worktrees->setDeletesConversations(keeps->isChecked());
        QObject::connect(keeps, &QAbstractButton::toggled, worktrees,
                         &TeamDeleteWorktrees::setDeletesConversations);
    }
    // Enter right after opening keeps the team. After open(), which focuses the first control.
    for (auto* button : dialog->findChildren<QAbstractButton*>())
        if (button->text() == tr("Cancel"))
            QTimer::singleShot(0, button, [button] { button->setFocus(Qt::PopupFocusReason); });
    return dialog;
}

void showTeamWorktrees(faifo::Dialog* dialog, const QJsonArray& rows, const QString& error) {
    auto* worktrees = dialog->findChild<TeamDeleteWorktrees*>();
    if (worktrees == nullptr || !worktrees->loading())
        return;
    if (error.isEmpty())
        worktrees->setRows(rows);
    else
        worktrees->setError(error);
}

std::optional<QJsonArray> chosenTeamWorktrees(const faifo::Dialog* dialog) {
    const auto* worktrees = dialog->findChild<TeamDeleteWorktrees*>();
    return worktrees ? std::optional(worktrees->chosen()) : std::nullopt;
}

QJsonArray chosenTeamWorktreeRows(const faifo::Dialog* dialog) {
    const auto* worktrees = dialog->findChild<TeamDeleteWorktrees*>();
    return worktrees ? worktrees->chosenRows() : QJsonArray{};
}

namespace {

bool ticked(const faifo::Dialog* dialog, const QString& name) {
    const auto* option = dialog == nullptr ? nullptr : dialog->findChild<QAbstractButton*>(name);
    return option != nullptr && option->isEnabled() && option->isChecked();
}

} // namespace

bool deletesTeamConversations(const faifo::Dialog* dialog) {
    return ticked(dialog, QStringLiteral("teamDeleteConversations"));
}

bool removesTeamWorktrees(const faifo::Dialog* dialog) {
    return ticked(dialog, QStringLiteral("teamDeleteWorktrees"));
}

QString teamWorktreesSummary(const QJsonObject& answer) {
    if (!answer.value(QStringLiteral("worktrees")).isObject())
        return tr("Its worktrees stay: this FaifoEngine does not remove them.");
    const QJsonObject worktrees = answer.value(QStringLiteral("worktrees")).toObject();
    const auto removed = worktrees.value(QStringLiteral("removed")).toArray().size();
    const auto kept = worktrees.value(QStringLiteral("kept")).toArray().size();
    QStringList parts;
    if (removed > 0)
        parts.append(removed == 1 ? tr("Removed 1 worktree.")
                                  : tr("Removed %1 worktrees.").arg(removed));
    if (kept > 0)
        parts.append(kept == 1 ? tr("Kept 1 worktree.") : tr("Kept %1 worktrees.").arg(kept));
    if (parts.isEmpty())
        parts.append(tr("No worktree to remove."));
    return parts.join(QLatin1Char(' '));
}

faifo::Dialog* teamKeptWorktrees(QWidget* anchor, const QJsonObject& answer,
                                 const QJsonArray& chosen, const QString& team,
                                 const bool refreshed) {
    const QJsonObject worktrees = answer.value(QStringLiteral("worktrees")).toObject();
    const QJsonArray kept = worktrees.value(QStringLiteral("kept")).toArray();
    const QJsonArray notes = worktrees.value(QStringLiteral("notes")).toArray();
    if (kept.isEmpty() && notes.isEmpty())
        return nullptr;
    QStringList lines;
    // What the dialog listed names each one by its branch too.
    const auto listed = [&chosen](const QString& path) {
        for (const QJsonValue& value : chosen)
            if (value.toObject().value(QStringLiteral("path")).toString() == path)
                return value.toObject();
        return QJsonObject{};
    };
    if (!chosen.isEmpty() && !kept.isEmpty() && answer.value(QStringLiteral("ok")).toBool()) {
        const QJsonArray removed = worktrees.value(QStringLiteral("removed")).toArray();
        qint64 freed = 0;
        for (const QJsonValue& path : removed)
            freed += listed(path.toString()).value(QStringLiteral("size_bytes")).toInteger();
        QString head = (refreshed ? tr("%1 is refreshed.") : tr("%1 is deleted.")).arg(team);
        if (removed.size() > 0)
            head += QLatin1Char(' ') +
                    (removed.size() == 1
                         ? tr("1 worktree was deleted, freeing %1.").arg(team_storage::size(freed))
                         : tr("%1 worktrees were deleted, freeing %2.")
                               .arg(removed.size())
                               .arg(team_storage::size(freed)));
        head += QLatin1Char(' ') +
                (kept.size() == 1
                     ? tr("1 that you chose to delete is still there:")
                     : tr("%1 that you chose to delete are still there:").arg(kept.size()));
        lines.append(head);
    }
    for (const QJsonValue& row : kept) {
        const QString path = row.toObject().value(QStringLiteral("path")).toString();
        const QString reason = row.toObject().value(QStringLiteral("reason")).toString();
        const QString branch = listed(path).value(QStringLiteral("branch")).toString();
        lines.append(branch.isEmpty()
                         ? tr("%1 — %2").arg(path, reason)
                         : branch + QLatin1Char('\n') + path + QLatin1Char('\n') + reason);
    }
    for (const QJsonValue& note : notes)
        lines.append(note.toString());
    return keptDialog(anchor, tr("Some worktrees stay"), lines, "teamKeptWorktreesDialog",
                      "teamKeptWorktreesText");
}

faifo::Dialog* teamKeptConversations(QWidget* anchor, const QJsonObject& answer) {
    const QJsonArray kept = answer.value(QStringLiteral("conversations"))
                                .toObject()
                                .value(QStringLiteral("kept"))
                                .toArray();
    if (kept.isEmpty())
        return nullptr;
    QStringList lines;
    for (const QJsonValue& row : kept) {
        const QString title = row.toObject().value(QStringLiteral("title")).toString();
        lines.append(tr("%1 — %2").arg(title.isEmpty() ? tr("Untitled conversation") : title,
                                       row.toObject().value(QStringLiteral("reason")).toString()));
    }
    return keptDialog(anchor, tr("Some conversations stay"), lines, "teamKeptConversationsDialog",
                      "teamKeptConversationsText");
}

faifo::Dialog* teamHandoverConfirmation(QWidget* anchor, const QJsonObject& team) {
    return confirmation(
        anchor, tr("Hand over to a new context?"),
        tr("The leader of %1 writes a handover note, then continues with a new context, "
           "once its current turn ends. The chat, the team and its tasks stay.")
            .arg(name(team)),
        tr("Hand over"), "teamHandoverDialog", nullptr, faifo::ButtonVariant::Primary);
}

faifo::Dialog* teamLeaveConfirmation(QWidget* anchor, const QJsonObject& team,
                                     const QString& memberName) {
    return confirmation(
        anchor, tr("Remove %1 from %2?").arg(memberName, name(team)),
        tr("The conversation and its history stay, back among the repository's "
           "conversations. Its open tasks are unassigned for the leader to give out again."),
        tr("Remove"), "teamLeaveDialog");
}

} // namespace faifocode
