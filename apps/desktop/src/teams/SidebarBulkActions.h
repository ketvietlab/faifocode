#pragma once

// Archive and Delete for several conversations and teams selected together in the sidebar.
// What each action does to what, worked out apart from MainWindow so it can be tested:
// - Delete: a conversation is deleted; a selected team's member conversations are deleted, its
//   leader's never, and the team stays. A leader selected on its own stays too.
// - Archive: a conversation is archived (the daemon refuses a team member's); a selected team is
//   deleted together with every member conversation, its leader's included, and its worktrees.
//   A worktree with local changes stays unless the user ticks "Also delete worktrees with
//   changes".

#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVariantList>

class QWidget;

namespace faifo {
class Dialog;
}

namespace faifocode {

struct BulkConversation {
    QString path; // worktree
    QString id;
    QString sessionId;
    QString role; // team role, empty off a team
    bool running = false;
};

struct BulkTeam {
    QString id;
    QString name;
    QString repository;
    QList<BulkConversation> members; // leader included
    QStringList taskWorktrees;       // the worktrees its tasks record
};

struct BulkSelection {
    // Conversations selected on their own, without those of a selected team.
    QList<BulkConversation> conversations;
    QList<BulkTeam> teams;
};

enum class BulkAction { Archive, Delete };

// A worktree an archived team leaves, and the repository it is linked to.
struct BulkWorktree {
    QString repository;
    QString worktree;
};

// `selected` are the sidebar's selection maps ("path", "id", "sessionId", "teamRole").
// `teams` the selected teams as the daemon describes them, `conversationsByPath` every listed
// conversation by worktree ("id", "sessionId", "running").
[[nodiscard]] BulkSelection bulkSelection(const QVariantList& selected,
                                          const QList<QJsonObject>& teams,
                                          const QHash<QString, QVariantList>& conversationsByPath);

struct BulkPlan {
    QList<QPair<QString, QString>> archive; // worktree path, conversation id
    QList<QPair<QString, QString>> remove;  // worktree path, conversation id
    QStringList deletedTeams;               // team ids deleted with their conversations
    int leadersKept = 0;                    // leaders a Delete leaves
    int running = 0;                        // running conversations the action would touch
};

[[nodiscard]] BulkPlan bulkPlan(const BulkSelection& selection, BulkAction action);

// Asks before the action; says how many conversations and teams it touches and what stays.
// While any of them runs it only says to stop them first. For Archive with teams it carries the
// "bulkForceWorktrees" check box, off by default; not with `keepsChanged`, for a machine whose
// daemon always keeps a worktree with changes. The caller connects accepted() and opens it.
[[nodiscard]] faifo::Dialog* bulkActionConfirmation(QWidget* anchor, BulkAction action,
                                                    const BulkPlan& plan,
                                                    bool keepsChanged = false);
[[nodiscard]] bool discardsWorktreeChanges(const faifo::Dialog* dialog);

} // namespace faifocode
