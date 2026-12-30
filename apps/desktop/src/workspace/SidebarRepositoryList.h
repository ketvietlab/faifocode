#pragma once

#include "workspace/SidebarMachineSettings.h"
#include "workspace/SidebarRepositoryPins.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QPoint>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVector>
#include <QWidget>

#include <optional>

namespace faifo {
class SidebarRepositoryHeader;
class SidebarRow;
class SidebarSectionLabel;
class SidebarTeamBranch;
class SidebarTreeGuide;
} // namespace faifo
class QKeyEvent;
class QMimeData;
class QMenu;
class QLabel;
class QTimer;
class QVBoxLayout;

namespace faifocode {

// A team's folder inside its repository (ADR 0114, #464). `members` are conversation maps in the
// folder's order, leader first; each carries "teamRole" and its locked role tag in "tags", whose
// label the row says as the member's role.
struct SidebarTeam final {
    QString id;
    QString name;
    int openDecisions{0};
    bool full{false};
    // T-89: why the branch's + takes no member (team_roles::fullReason), or empty when it can.
    QString addRefusal;
    QVariantList members;
    QString activity;
    // Tasks done of all the team has, from one copy of the team; none while it has no task.
    int tasksDone{0};
    int tasksTotal{0};

    friend bool operator==(const SidebarTeam&, const SidebarTeam&) = default;
};

// One repository in the product sidebar. Conversations are the navigation unit;
// each conversation map carries the worktree it runs in as "path" and whether it
// is the window's current conversation as "selected".
// Whether the user is looking at a row's conversation. "selected" is the row of the open one, also
// while another page covers it; a source that knows says so in "viewed".
[[nodiscard]] inline bool sidebarConversationViewed(const QVariantMap& conversation) {
    return conversation
        .value(QStringLiteral("viewed"), conversation.value(QStringLiteral("selected")))
        .toBool();
}

struct SidebarRepository final {
    QString path;
    QString name;
    bool active{false};
    QVariantList conversations;
    // Listed before the repository's other conversations; none without teams/1.
    QVector<SidebarTeam> teams;
    // T-92: whether the user may pin it (this Mac's repositories; not another machine's), and
    // its place among the pinned ones, from 0, or -1. SidebarRepositoryList sets the place of a
    // pinnable repository from its pins.
    bool pinnable{false};
    int pinOrder{-1};
    // T-58: its place in the order the user dragged, from 0, or -1. Set as pinOrder is.
    int place{-1};
    // Whether a machine window offers to remove it. Pinnable repositories follow
    // setRepositoryRemovalAvailable alone.
    bool removable{false};

    friend bool operator==(const SidebarRepository& left, const SidebarRepository& right) {
        return left.path == right.path && left.name == right.name && left.active == right.active &&
               left.conversations == right.conversations && left.teams == right.teams &&
               left.pinnable == right.pinnable && left.pinOrder == right.pinOrder &&
               left.place == right.place && left.removable == right.removable;
    }
};

// Conversations by "lastTurnStartedAt", newest first, then title and id. Repositories: the
// pinned ones first, in their pin order; then the ones with a place in the dragged order, by
// place; then name and path. Conversation and team
// activity and the active selection never change the order of repository groups.
void sortSidebarRepositories(QVector<SidebarRepository>& repositories);

// ADR 0143: a conversation an agent started (its "spawnedBy" names the owner's daemon session)
// is listed under its owner, in the owner's "agentChildren", when the owner is listed in the
// same repository: under a conversation of no team or under a team member. Two levels below a
// conversation of no team, one below a team member; deeper ones are listed at the last level.
// A child whose owner is elsewhere stays where it was. Nested input is flattened first, so
// nesting twice gives the same tree; children keep the order of sortSidebarRepositories.
void nestSidebarAgentChildren(QVector<SidebarRepository>& repositories);

// The repository list of FaifoCode Pro is the tree of the Qt mock (mockups/qt, "Sidebar tree"):
// a repository is the root, its teams are branches under it, "Conversations (n)" labels the
// conversations of no team where the repository has teams, and every conversation is one line.
// The parts are faifo-qt's sidebar tree (FaifoSidebarTree.h); they share the columns of their
// level, so the text edges hold at every zoom.
class SidebarRepositoryList final : public QWidget {
    Q_OBJECT

  public:
    explicit SidebarRepositoryList(QWidget* parent = nullptr,
                                   const QString& machineId = sidebar_machine::kThisComputer);

    // The machine whose repositories these are; every signal about a row carries it.
    [[nodiscard]] QString machineId() const { return machineId_; }
    // The same machine under a new id; the owner moved its settings.
    void setMachineId(const QString& machineId) {
        machineId_ = machineId;
        pins_.setMachine(machineId);
    }
    // Whether the filter leaves anything to show; true without a filter.
    [[nodiscard]] bool hasFilterMatches() const;
    // Whether the list itself says that nothing matches.
    void setEmptyNoticeShown(bool shown);
    // The widgets Tab stops at, in the order shown.
    [[nodiscard]] QList<QWidget*> tabStops() const;

    void applyZoom(int zoomPercent);
    void setFilterText(const QString& text);
    [[nodiscard]] QString filterText() const { return filterText_; }
    void setRepositories(const QVector<SidebarRepository>& repositories);
    // Keep the repository's add menu while a Teams-capable daemon reconnects.
    // `refusal` keeps the menu too and says why it starts no team (ADR 0144).
    void setTeamsAvailable(bool available, bool reconnecting = false, const QString& refusal = {}) {
        teamsAvailable_ = available;
        teamsReconnecting_ = reconnecting || !refusal.isEmpty();
        teamsRefusal_ = refusal;
    }
    // Whether the teams of the next setRepositories() are all the daemon has. Only then are
    // the stored folds of a team that is not among them forgotten.
    void setTeamsListed(bool listed) { teamsListed_ = listed; }
    // A conversation of `repositoryPath` dragged onto the folder of `teamId` joins as a developer:
    // same repository, a team that is not full, and not on a team already.
    [[nodiscard]] bool acceptsDrop(const QString& teamId, const QString& repositoryPath,
                                   const QString& sessionId) const;

    static constexpr char kConversationMimeType[] = "application/x-faifocode-conversation";
    // T-58: a repository's header dragged to another place; the data is its path.
    static constexpr char kRepositoryMimeType[] = "application/x-faifocode-repository";
    // The machine a drag of either kind started on; none means this computer.
    static constexpr char kMachineMimeType[] = "application/x-faifocode-machine";
    // A repository can be moved when it can be pinned, another of its group (pinned or not) is
    // listed, and no filter is set.
    [[nodiscard]] bool canDragRepository(const QString& path) const;

    // What the tree is built on, as the mock's Sidebar.layoutProblems checks it: a repository's
    // name, its "Conversations" label and its conversations' titles share a left edge; a team's
    // name and its members' titles the same; a team's mark stands over its members' marks; every
    // conversation is one line high. Empty when the visible tree holds all of them.
    [[nodiscard]] QStringList layoutProblems() const;

    // T-92: pins a pinnable repository to the top, after those pinned before, or unpins it.
    void setRepositoryPinned(const QString& path, bool pinned);
    [[nodiscard]] const SidebarRepositoryPins& pins() const { return pins_; }
    void setRepositoryRemovalAvailable(bool available) { repositoryRemovalAvailable_ = available; }
    // While a repository is being removed its menu says so instead of offering it again.
    void setRepositoryRemovalPending(const QString& path, bool pending);
    // The ids of the teams drawn under a repository, which is what the user can see there.
    [[nodiscard]] QSet<QString> listedTeams(const QString& path) const;
    // The repository header's local context actions. The caller owns the menu.
    [[nodiscard]] QMenu* createRepositoryMenu(const QString& path, QWidget* parent);

    // Several conversations and teams selected together, for actions on all of them: ⌘-click
    // (Ctrl elsewhere) adds or removes one, Shift-click selects every row from the last one
    // clicked, a plain click or Escape clears. Keys are "c:<conversation id>" and "t:<team id>".
    // Unfolds what hides a conversation, by its daemon session id, or a team where `sessionId`
    // is empty, and asks for it to be scrolled to with revealReady(). One that is not listed yet
    // is waited for until revealWaitMs passed. A filter is the owner's to clear.
    void reveal(const QString& teamId, const QString& sessionId);
    // The row or team branch that is being revealed; null while it is not built.
    [[nodiscard]] QWidget* revealedWidget() const;
    static constexpr int revealWaitMs = 10000;

    [[nodiscard]] QStringList selectedKeys() const;
    void clearSelection();

  signals:
    // reveal() found its target and unfolded what holds it.
    void revealReady();
    // A conversation changed visual status without rebuilding its row; the owner redraws its
    // Symbol icon pixmap using the current palette.
    void iconPresentationChanged();
    void repositoryRequested(const QString& path, const QString& machineId);
    void repositoryRemovalRequested(const QString& path, const QString& machineId);
    void newConversationRequested(const QString& repositoryPath, const QString& machineId);
    void conversationRenameRequested(const QString& worktreePath, const QString& conversationId,
                                     const QString& machineId);
    void conversationRequested(const QString& worktreePath, const QString& conversationId,
                               const QString& machineId);
    void conversationContextMenuRequested(const QString& worktreePath,
                                          const QString& conversationId, const QString& machineId);
    // The repository's menu: Attention at this repository.
    void attentionRequested(const QString& repositoryPath, const QString& machineId);
    void newTeamRequested(const QString& repositoryPath, const QString& machineId);
    void teamRequested(const QString& teamId, const QString& machineId);
    void teamMenuRequested(const QString& teamId, const QString& machineId);
    // T-89: the team branch's + was pressed, by mouse or keyboard, on a team with room.
    void teamAddMemberRequested(const QString& teamId, const QString& machineId);
    void teamJoinRequested(const QString& teamId, const QString& sessionId,
                           const QString& machineId);
    // The context menu of a selection of two or more. `conversations` are maps with the row's
    // "path" (worktree), "id", "sessionId" and "teamRole" (empty off a team), in sidebar order.
    void selectionContextMenuRequested(const QVariantList& conversations,
                                       const QStringList& teamIds, const QString& machineId);
    // The user began or changed a selection of several rows.
    void selectionStarted(const QString& machineId);
    void focusChainChanged();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    // Escape from a focused row or team name clears the selection.
    void keyPressEvent(QKeyEvent* event) override;
    // Takes the drags of repository headers, from anywhere in the list.
    bool event(QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

  private:
    bool repositoryRemovalAvailable_{false};
    QSet<QString> pendingRemovals_;
    faifo::SidebarRow* createRow(QWidget* parent, const QVariantMap& conversation, int level);
    void updateRow(faifo::SidebarRow* row, const QVariantMap& conversation) const;
    // The conversations an agent of `owner`'s row started: a label with their count and a fold,
    // then their rows along a guide one level deeper. Null when it started none.
    QWidget* createAgentChildren(QWidget* parent, faifo::SidebarRow* ownerRow,
                                 const QVariantMap& owner, int ownerLevel,
                                 const QString& repositoryPath);
    // Shows each owner's children as its fold says, and counts them.
    void presentAgentChildren();
    // While filtering: children are shown when they match, with every owner above them.
    void filterAgentChildren(QWidget* group, const QString& query, bool repositoryMatch);
    [[nodiscard]] bool agentChildrenExpanded(const QString& ownerId) const;
    void toggleAgentChildren(const QString& ownerId);
    QWidget* createTeamFolder(QWidget* group, const SidebarRepository& repository,
                              const SidebarTeam& team);
    void updateTeamFolders(const QVector<SidebarRepository>& repositories);
    void presentTeamHeader(QWidget* folder, const SidebarTeam& team, bool folded);
    [[nodiscard]] const SidebarTeam* teamOfFolder(const QWidget* folder) const;
    // The leader's row, then "Members (n)" with everyone else (SidebarRepositoryListMembers.cpp).
    void addTeamMembers(faifo::SidebarTreeGuide* guide, const SidebarRepository& repository,
                        const SidebarTeam& team);
    void presentMembers(QWidget* folder, const SidebarTeam& team);
    // While filtering: Members is open and counts its matches.
    void filterMembers(QWidget* folder);
    void toggleMembers(const QString& key);
    void loadExpandedMembers();
    void storeExpandedMembers(const QStringList& keys) const;
    [[nodiscard]] bool teamFolded(const QString& key) const;
    [[nodiscard]] bool membersExpanded(const QString& key) const;
    // Opens, for this session, what hides `member` of the team at `key`.
    void peekMember(const QString& key, const QVariantMap& member);
    void followSelection(const QVector<SidebarRepository>& repositories);
    void presentTeamFolders(QWidget* group);
    // A team's fold is stored for its repository: team ids are numbered per daemon, so another
    // machine's `teams/1` is a different team.
    static QString teamFoldKey(const QString& repositoryPath, const QString& teamId);
    void loadCollapsedTeams();
    void setTeamFolded(const QString& repositoryPath, const QString& teamId, bool folded);
    // Unfolds the way to the target of reveal(); false while it is not listed.
    bool unfoldRevealed();
    // After the list changed: whether what reveal() waits for is there now.
    void continueReveal();
    // Forgets the folds of teams that left a listed repository, once setTeamsListed(true).
    void forgetMissingTeams(const QVector<SidebarRepository>& repositories);
    bool handleDrag(QObject* watched, QEvent* event);
    [[nodiscard]] bool fromThisMachine(const QMimeData* data) const;
    // Moving repositories (SidebarRepositoryListOrder.cpp). `group` of a repository is the
    // indexes in repositories_ of the movable ones pinned as it is, in the order shown.
    [[nodiscard]] QVector<qsizetype> repositoryGroup(const QString& path) const;
    [[nodiscard]] qsizetype placeInGroup(const QVector<qsizetype>& group,
                                         const QString& path) const;
    // Moves a repository to `to` among its group and stores that order.
    void moveRepository(const QString& path, qsizetype to);
    void addMoveActions(QMenu* menu, const QString& path);
    bool handleHeaderDrag(QObject* watched, QEvent* event);
    // Where a drop at `position` would put the repository, 0 to the group's size; none over
    // the other group.
    [[nodiscard]] std::optional<qsizetype> dropSlot(const QString& path,
                                                    const QPoint& position) const;
    // Draws the drop line for the drag at dragPosition_, or hides it.
    void presentDropLine();
    void scrollForDrag();
    void endRepositoryDrag();
    QPointer<QWidget> pressedHeader_;
    // The repository being dragged over this list, and where, in global coordinates.
    QString draggedPath_;
    QPoint dragPosition_;
    QWidget* dropLine_{nullptr};
    QTimer* dragScroll_{nullptr};
    void onRepositoryAction(const QString& path, QWidget* anchor);
    void markConversationSeen(const QString& conversationId);
    void updateRows(const QVector<SidebarRepository>& repositories);
    void applyPresentation();
    void applyFilter();
    [[nodiscard]] QSet<QString> listedConversationIds(const SidebarRepository& repository) const;
    void onRepositoryHeaderClicked(const QString& path);
    void persistCollapsedRepositories() const;
    // Multiple selection (SidebarRepositoryListSelection.cpp). A click with ⌘ or Shift changes
    // the selection and is consumed; a plain click clears it and goes on.
    bool selectionClick(const QString& key);
    // A context menu on a row of a selection of two or more is the selection's; true then.
    bool selectionMenu(const QString& key);
    // The selectable keys of the rows and team branches shown, top to bottom.
    [[nodiscard]] QStringList shownSelectionKeys() const;
    [[nodiscard]] QString currentSelectionKey() const;
    // Drops keys whose rows left the list, then draws the selection on rows and branches.
    void presentSelection();
    QSet<QString> selection_;
    QString selectionAnchor_;
    Qt::KeyboardModifiers clickModifiers_;

    // T-92: a small pin drawn at the end of a pinned repository's name row.
    void presentPinMark(faifo::SidebarRepositoryHeader* header, bool pinned) const;

    // What a repository's group is built from: its widgets are rebuilt only when this changes.
    // Only the rows it previews are built (five, plus running and selected ones); the rest are
    // built when "Show N more" is pressed or matched by a filter, so hidden history costs no
    // widgets.
    [[nodiscard]] QStringList groupStructure(const SidebarRepository& repository) const;
    QWidget* createGroup(const SidebarRepository& repository);
    // Builds the groups whose structure changed, keeps the others, and lays them out in order.
    void presentGroups(const QVector<SidebarRepository>& repositories);
    // "Show N more": builds the rest of a group's rows where they belong, keeping the group.
    void expandGroup(const QString& path);
    // The Tab order follows the groups as shown, also after only some were rebuilt.
    void orderFocusChain();

    QVBoxLayout* layout_{nullptr};
    QLabel* filterEmpty_{nullptr};
    QString filterText_;
    QVector<SidebarRepository> repositories_;
    // Parallel to groups_: each group's structure and its built rows by conversation id.
    QVector<QStringList> groupStructures_;
    QVector<QHash<QString, faifo::SidebarRow*>> groupRows_;
    // The group createRow registers rows in while one is built.
    QHash<QString, faifo::SidebarRow*>* buildingRows_{nullptr};
    QVector<faifo::SidebarRepositoryHeader*> headers_;
    QVector<QWidget*> groups_;
    QVector<QWidget*> folders_;
    QSet<QString> collapsedPaths_;
    SidebarRepositoryPins pins_;
    QSet<QString> collapsedTeams_;
    bool collapsedTeamsLoaded_{false};
    // Teams whose Members the user unfolded, and what the app opened for this session only.
    QSet<QString> expandedMembers_;
    QSet<QString> peekedTeams_;
    QSet<QString> peekedMembers_;
    QString lastSelected_;
    bool teamsListed_{false};
    QString machineId_;
    bool emptyNoticeShown_{true};
    bool filterMatches_{true};
    // Owners of agent children by conversation id, as last listed, and their children's blocks.
    QHash<QString, QVariantMap> agentOwners_;
    QVector<QPointer<QWidget>> agentBlocks_;
    // Folds the user chose, by owner conversation id; the others follow their live children.
    QHash<QString, bool> agentFolds_;
    QStringList agentFoldOrder_;
    bool agentFoldsLoaded_{false};
    QPointer<faifo::SidebarRow> pressedRow_;
    QPoint pressPosition_;
    bool teamsAvailable_{false};
    bool teamsReconnecting_{false};
    QString teamsRefusal_;
    QSet<QString> showAllPaths_;
    // Conversations selected while the window was open; their rows stay in the preview.
    QSet<QString> revealedIds_;
    // Completion is new until the user opens that conversation during this application session.
    QSet<QString> seenConversationIds_;
    QString revealTeam_;
    QString revealSession_;
    // Running while the target of reveal() is not listed yet.
    QDeadlineTimer revealDeadline_;
    bool revealWaiting_{false};
    bool built_{false};
};

} // namespace faifocode
