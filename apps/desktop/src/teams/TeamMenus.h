#pragma once

#include <QColor>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QString>
#include <QVariant>
#include <optional>

#include <functional>

class QAction;
class QMenu;
class QWidget;

namespace faifo {
class Dialog;
}

namespace faifocode {

// ADR 0114 and #464: the sidebar's team entries. Every disabled entry says why in
// faifo::Style::kDescriptionProperty, as the conversation menu does.
namespace team_roles {
inline constexpr int maximumDevelopers = 10;
// T-23: a team has up to three reviewers; with none, the leader reviews.
inline constexpr int maximumReviewers = 3;
[[nodiscard]] QString label(const QString& role);
[[nodiscard]] QColor color(const QString& role);
// Leader first, then developers, then the reviewer; the daemon's order within a role.
[[nodiscard]] int order(const QString& role);
// T-89: why the team takes no one more, once both its developer and its reviewer side are full,
// or empty while either has room. The sidebar's +, the ⋯ menu and the team page share it.
[[nodiscard]] QString fullReason(const QJsonObject& team);
} // namespace team_roles

namespace team_states {
// The task states in the order of the page's filter.
[[nodiscard]] QStringList all();
// "To do", …, "Ready to merge" (#468), "Done".
[[nodiscard]] QString label(const QString& state);
} // namespace team_states

struct TeamFolderMenuActions {
    QAction* open = nullptr;
    QAction* addMember = nullptr;
    QAction* remove = nullptr;
};
// `remove`: also Delete team…; the sidebar's ⋯ leaves it to TeamSettingsMenu, which ends with it.
TeamFolderMenuActions addTeamFolderMenuActions(QMenu& menu, const QJsonObject& team,
                                               bool remove = true);

// The repository's + when teams are available.
struct RepositoryAddMenuActions {
    QAction* conversation = nullptr;
    QAction* team = nullptr;
};
RepositoryAddMenuActions addRepositoryAddMenuActions(QMenu& menu, const QString& refusal = {});

// Runs a menu's choice once the closed menu has left the screen. A faifo::Dialog over the Agent
// Workspace draws a snapshot of the screen beneath its backdrop; opened while the menu was still
// on screen, the snapshot kept the menu, which then seemed not to close.
inline constexpr int kMenuCloseMs = 150;
void afterMenuCloses(QObject* context, std::function<void()> action);

// The conversation menu's team entries: "Add to <team>" for each team of its repository while
// it is on none, or "Remove from <team>…" while it is on one. Each action carries the team id
// as its data. `sessionId` is the conversation's daemon session. With `handsOver`
// (teams.leader_handover/1) the leader's menu also has "Hand over to a new context…".
struct ConversationTeamActions {
    QList<QAction*> join;
    QAction* leave = nullptr;
    QAction* handOver = nullptr;
};
ConversationTeamActions addConversationTeamActions(QMenu& menu, const QList<QJsonObject>& teams,
                                                   const QString& sessionId,
                                                   bool handsOver = false);

// Why `sessionId` cannot join `team`, or empty when it can.
[[nodiscard]] QString joinRefusal(const QJsonObject& team, const QString& sessionId);
// Why `sessionId` cannot leave `team` from the menu, or empty when it can.
[[nodiscard]] QString leaveRefusal(const QJsonObject& team, const QString& sessionId);

// The conversations of a team's members this window lists: where each is and its id, and how
// many of them are running a turn (a running conversation cannot be deleted).
struct TeamMemberConversations {
    QList<QPair<QString, QString>> conversations; // worktree path, conversation id
    int running = 0;
};
// `conversationsByPath` maps a worktree path to its conversations as the sidebar lists them
// ("id", "sessionId", "running").
[[nodiscard]] TeamMemberConversations
teamMemberConversations(const QJsonObject& team,
                        const QHash<QString, QVariantList>& conversationsByPath);

// Delete team… and Remove from team… ask first and say what stays. The caller connects
// accepted() and opens it. Delete team… offers to delete the members' conversations too
// (the "teamDeleteConversations" check box, on by default). `engineDeletes` says the engine
// stops and deletes them itself (teams.delete_conversations/1), and a note says what happens to
// the running ones; without it the box is off and unavailable while any of them runs. When a done
// task records a worktree it also offers to remove the done tasks' worktrees (T-10:
// "teamDeleteWorktrees", on by default). With `choosesWorktrees` (teams.delete_worktrees/1) it
// lists each worktree instead (T-69, TeamDeleteWorktrees), and waits for showTeamWorktrees.
faifo::Dialog* teamDeleteConfirmation(QWidget* anchor, const QJsonObject& team,
                                      const TeamMemberConversations& members = {},
                                      bool engineDeletes = false, bool choosesWorktrees = false);
// team.worktrees.list's answer, or why there is none.
void showTeamWorktrees(faifo::Dialog* dialog, const QJsonArray& rows, const QString& error = {});
// The ticked worktrees as team.delete takes them, and their whole rows. None without the list.
[[nodiscard]] std::optional<QJsonArray> chosenTeamWorktrees(const faifo::Dialog* dialog);
[[nodiscard]] QJsonArray chosenTeamWorktreeRows(const faifo::Dialog* dialog);
// Whether the user ticked "Also delete its conversations" in a Delete team… dialog.
[[nodiscard]] bool deletesTeamConversations(const faifo::Dialog* dialog);
// Whether "Also remove the worktrees of its merged tasks" is ticked in a Delete team… dialog.
[[nodiscard]] bool removesTeamWorktrees(const faifo::Dialog* dialog);
// T-10: team.delete's answer with remove_worktrees in a line for the status bar, and a dialog
// that names each worktree kept with its reason (null when none was kept).
[[nodiscard]] QString teamWorktreesSummary(const QJsonObject& answer);
// `chosen` (chosenTeamWorktreeRows) and the team's name say it as the choice was made.
faifo::Dialog* teamKeptWorktrees(QWidget* anchor, const QJsonObject& answer,
                                 const QJsonArray& chosen = {}, const QString& team = {},
                                 bool refreshed = false);
// The members' conversations team.delete could not delete, each with the engine's reason (null
// when none stayed).
faifo::Dialog* teamKeptConversations(QWidget* anchor, const QJsonObject& answer);
// Says what a leader's handover changes and what stays.
faifo::Dialog* teamHandoverConfirmation(QWidget* anchor, const QJsonObject& team);
faifo::Dialog* teamLeaveConfirmation(QWidget* anchor, const QJsonObject& team,
                                     const QString& memberName);

} // namespace faifocode
