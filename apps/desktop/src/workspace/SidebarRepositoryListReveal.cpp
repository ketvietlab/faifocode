// Bringing a conversation or a team into view, for a page that opened it from elsewhere, such as
// Attention: what is folded above it opens, and a conversation past "Show N more" is built.
#include "FaifoSidebarTree.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarRepositoryListDetail.h"

namespace faifocode {
namespace {

// The conversation ids from `conversation` down to the one of `session`, both included; empty
// when it is not among them.
QStringList wayTo(const QVariantMap& conversation, const QString& session) {
    const QString id = conversation.value(QStringLiteral("id")).toString();
    if (conversation.value(QStringLiteral("sessionId")).toString() == session)
        return {id};
    for (const QVariant& child : sidebar_list::agentChildrenOf(conversation))
        if (const QStringList way = wayTo(child.toMap(), session); !way.isEmpty())
            return QStringList{id} + way;
    return {};
}

QStringList wayTo(const QVariantList& conversations, const QString& session) {
    for (const QVariant& conversation : conversations)
        if (const QStringList way = wayTo(conversation.toMap(), session); !way.isEmpty())
            return way;
    return {};
}

} // namespace

void SidebarRepositoryList::reveal(const QString& teamId, const QString& sessionId) {
    revealTeam_ = sessionId.isEmpty() ? teamId : QString{};
    revealSession_ = sessionId;
    revealWaiting_ = !revealTeam_.isEmpty() || !revealSession_.isEmpty();
    revealDeadline_.setRemainingTime(revealWaitMs);
    continueReveal();
}

void SidebarRepositoryList::continueReveal() {
    if (!revealWaiting_)
        return;
    if (revealDeadline_.hasExpired()) {
        revealWaiting_ = false; // Listed later, it would no longer be what the user came to see.
    } else if (unfoldRevealed()) {
        revealWaiting_ = false;
        emit revealReady();
    }
}

bool SidebarRepositoryList::unfoldRevealed() {
    for (const SidebarRepository& repository : std::as_const(repositories_)) {
        QStringList way;
        bool found = false;
        for (const SidebarTeam& team : repository.teams) {
            if (revealSession_.isEmpty()) {
                found = team.id == revealTeam_;
            } else if (way = wayTo(team.members, revealSession_); !way.isEmpty()) {
                found = true;
                for (const QVariant& member : team.members)
                    if (!wayTo(member.toMap(), revealSession_).isEmpty())
                        peekMember(teamFoldKey(repository.path, team.id), member.toMap());
            }
            if (found)
                break;
        }
        if (!found && !revealSession_.isEmpty()) {
            way = wayTo(repository.conversations, revealSession_);
            found = !way.isEmpty();
            if (found)
                revealedIds_.insert(way.first());
        }
        if (!found)
            continue;
        if (collapsedPaths_.remove(repository.path))
            persistCollapsedRepositories();
        presentGroups(repositories_);
        // The last one is the target itself; those above it hold it in their folds.
        for (qsizetype index = 0; index + 1 < way.size(); ++index)
            if (!agentChildrenExpanded(way.at(index)))
                toggleAgentChildren(way.at(index));
        return true;
    }
    return false;
}

QWidget* SidebarRepositoryList::revealedWidget() const {
    if (!revealSession_.isEmpty()) {
        for (auto* row :
             findChildren<faifo::SidebarRow*>(QStringLiteral("productConversationButton")))
            if (row->property("sessionId").toString() == revealSession_)
                return row;
        return nullptr;
    }
    if (!revealTeam_.isEmpty())
        for (QWidget* folder : folders_)
            if (folder->property("teamId").toString() == revealTeam_)
                return folder->findChild<QWidget*>(QStringLiteral("productTeamFolderHeader"));
    return nullptr;
}

} // namespace faifocode
