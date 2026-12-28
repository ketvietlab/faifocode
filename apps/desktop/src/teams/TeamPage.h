#pragma once

#include "teams/TeamGoal.h"
#include "teams/TeamWorktreeDialog.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVariantMap>
#include <QWidget>

#include <array>
#include <optional>

class QLabel;
class QScrollArea;
class QTableWidget;
class QTabWidget;
class QVBoxLayout;

namespace faifo {
class Button;
class Choice;
class Dialog;
} // namespace faifo

namespace faifocode {

class TeamDirectory;
class PullRequestsPane;
struct WorkspacePullRequests;
namespace team_page {
class TaskRows;
class Text;
} // namespace team_page

// #466: where a team stands and what it needs from the user, in that order: what waits for
// the user, the tasks, the members, what happened. It follows team.changed without a reload,
// keeping its scroll position and any dialog it opened. Without the team (deleted, or a
// repository that has none) it explains teams and offers New team.
//
// The page is one column, at most 1120 px wide, that never scrolls sideways: text wraps or
// elides, a decision's choices continue on the next line, and the task columns and the member
// status that do not fit are left out (TeamPageParts.h).
class TeamPage final : public QWidget {
    Q_OBJECT

  public:
    TeamPage(TeamDirectory* teams, const QString& teamId, const QString& repository,
             QWidget* parent = nullptr);

    ~TeamPage() override;

    [[nodiscard]] QString teamId() const { return teamId_; }
    [[nodiscard]] QScrollArea* scrollArea() const { return scroll_; }
    [[nodiscard]] QTableWidget* tasksTable() const { return tasks_; }
    [[nodiscard]] QJsonArray updates() const { return updates_; }
    void setTaskFilter(const QString& state);
    // The state the board is narrowed to; empty for All.
    [[nodiscard]] QString taskFilter() const { return filter_; }
    // The Tasks board shows one planning round; none while the round and the id are empty.
    struct PlanFilter {
        qint64 round{0};
        QString legacyId;
        qint64 legacyRevision{-1};
        [[nodiscard]] bool active() const { return round > 0 || !legacyId.isEmpty(); }
    };
    [[nodiscard]] PlanFilter planFilter() const { return planFilter_; }
    // Puts a filter back without moving the page or the keyboard.
    void setPlanFilter(const PlanFilter& filter);
    // Names the goal's mentions and marks the numbers not on this computer.
    void setConversationDirectory(team_goal::ConversationDirectory directory);
    void setPullRequests(const WorkspacePullRequests& snapshot);
    void openPullRequests();
    [[nodiscard]] bool pullRequestsVisible() const;
    // Opens the task dialog (description, criteria, dependencies, history, Hand over…).
    faifo::Dialog* openTask(const QString& taskId);
    // Scrolls to a decision that waits and puts the keyboard on its first choice.
    void revealDecision(const QString& decisionId);

    // T-6: the page's sections, in their order. Each is built in a box of its own, and a change
    // of the team builds again only the sections whose data changed (TeamPageRefresh.cpp).
    enum class Section {
        Heading,
        Banners,
        Planning,
        Decisions,
        DecisionTrail,
        Tasks,
        DoneWorktrees,
        Members,
        Updates
    };
    static constexpr int kSections = 9;
    // How many times a section was built; the tests count rebuilds with it.
    [[nodiscard]] int sectionBuildsForTesting(Section section) const {
        return builds_.at(static_cast<int>(section));
    }

  signals:
    void conversationRequested(const QString& sessionId);
    void pullRequestsRequested();
    // A mention in the goal: `number` is the conversation's `@agent/` number.
    void mentionRequested(const QString& number);
    void addMemberRequested(const QString& teamId);
    // T-23: the banner's "Add a second reviewer".
    void addReviewerRequested(const QString& teamId);
    // T-3: Change provider…, for the whole team or the members left checked.
    void changeProviderRequested(const QString& teamId);
    void newTeamRequested(const QString& repository);
    void deleteRequested(const QString& teamId);
    void removeMemberRequested(const QString& teamId, const QString& sessionId);

  protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

  private:
    // Builds the whole page: the first time, and when the theme, the zoom, the width or what
    // the page holds beside the team (storage, drafts) changes.
    void rebuild();
    // The team changed: once per turn of the event loop, the sections whose data changed.
    void followTeam();
    void rebuildSections(const QList<Section>& sections);
    void buildSection(Section section, const QJsonObject& team, int at);
    // What a section shows of the team; a section is built again only when this changes.
    [[nodiscard]] QJsonValue sectionInput(Section section, const QJsonObject& team) const;
    void readUpdates();
    // ADR 0115: the page of Updates before the oldest one shown.
    void readOlderUpdates();
    // Where the keyboard focus is in the content, by object names: a rebuild puts it back.
    struct FocusPlace final {
        QString name;
        QString row;
        int index{-1};
        // Where the focus was inside the named widget, when it was on a part without a name.
        int part{-1};
    };
    [[nodiscard]] FocusPlace focusPlace() const;
    void restoreFocus(const FocusPlace& place);
    // T-56: the team's language ("en", "vi"), or empty before the team is known.
    [[nodiscard]] QString teamLanguage() const;
    // ADR 0144: a Linux machine that is away leaves its teams as last known. What would change
    // them is disabled; reading on, and opening a task or a conversation, still works.
    void applyReadOnly();
    void buildHeading(const QJsonObject& team);
    void buildBanners(const QJsonObject& team);
    void buildPlanning(const QJsonObject& team);
    // TeamPagePlanningCard.cpp: the card of an engine that computes the planning view.
    void confirmEndPullRequestPlanning(const QJsonObject& team, const QString& source);
    [[nodiscard]] bool usesPlanningView(const QJsonObject& team) const;
    [[nodiscard]] QString planningViewKey(const QJsonObject& team) const;
    void buildPlanningCard(const QJsonObject& team);
    void readPlanningView();
    void retryPlanningView();
    void newPlanning();
    void addPlanningUnavailable(QVBoxLayout* body, bool online);
    void addPlanningLine(QVBoxLayout* body, const QJsonObject& view, const QString& title,
                         const QString& detail, bool canStart, bool history,
                         const QJsonObject& team);
    void addClosedRound(QVBoxLayout* body, const QJsonObject& team, const QJsonObject& view);
    void addOpenRound(QVBoxLayout* body, const QJsonObject& team, const QJsonObject& view);
    void addPlanningDocuments(QVBoxLayout* body, const QJsonObject& view);
    [[nodiscard]] QWidget* earlierPlanButton(QWidget* parent);
    // Shows one planning round on the Tasks board: by its number, or by the id and revision of
    // an engine without the planning view.
    void showPlanRound(qint64 round, const QString& legacyId, qint64 legacyRevision);
    void clearPlanRound();
    [[nodiscard]] bool inPlanFilter(const QJsonObject& task) const;
    void addPlanFilterChip();
    void buildPlanDocument();
    // TeamPagePlanPullRequest.cpp: planning by the leader's pull request.
    void buildPullRequestPlanning(const QJsonObject& team);
    void addActiveSddHandoffProgress(QVBoxLayout* layout, const QJsonObject& team);
    void openPlanDocument();
    void buildPlanningEntry(const QJsonObject& team);
    void buildPlanningRound(const QJsonObject& team, const QJsonObject& round);
    void startPlanning();
    void sendPlanning(const QJsonObject& round, const QString& action, const QString& source,
                      QJsonObject payload = {});
    void buildDecisions(const QJsonObject& team);
    void buildDecisionTrail(const QJsonObject& team);
    void stageDecisionAnswer(const QString& id, const QString& answer, bool debounce = false);
    void flushDecisionAnswers();
    [[nodiscard]] QVariantMap decisionAnswers() const;
    void refreshDecisionSubmit();
    void submitDecisions();
    [[nodiscard]] QString decisionSettingsKey() const;
    [[nodiscard]] QJsonArray stagedDecisionAnswers() const;
    // A decision's last choice, "Other…", and the field it opens.
    [[nodiscard]] faifo::Choice* decisionOther(QWidget* card, const QString& id);
    [[nodiscard]] QWidget* decisionDraft(QWidget* card, const QString& id);
    void buildTasks(const QJsonObject& team);
    void buildMembers(const QJsonObject& team);
    // ADR 0114 §10 (TeamPageStorage.cpp): the disk under the team's worktrees and the worktrees
    // of its done tasks, read again with the team and every minute.
    void readStorage();
    // The done tasks and their worktrees, as one string to compare.
    [[nodiscard]] static QString doneTasks(const QJsonObject& team);
    void buildDiskBanner();
    void buildDoneWorktrees(const QJsonObject& team);
    // T-23 (TeamPageCleanup.cpp): the daemon's background cleanup of done worktrees. Its state
    // is the daemon's, read with the storage, so it is there when the page is opened again.
    [[nodiscard]] bool cleanupRuns() const;
    [[nodiscard]] bool hasCleanupSummary() const;
    void buildCleanupSummary();
    void lockRemoval(faifo::Button* remove, const QString& taskId, const QString& removal);
    void buildRemovalSummary();
    void forgetStaleRemoval();
    void buildUpdates();
    void buildEmpty();
    void fillTasks();
    void addSection(const QString& title, const QString& count, const char* name,
                    QWidget* trailing = nullptr);
    [[nodiscard]] static QString memberName(const QJsonObject& team, const QString& sessionId);
    // Wide enough for the lane column and the members' status.
    [[nodiscard]] bool roomy() const;
    // Too narrow for a member's lane beside its name.
    [[nodiscard]] bool compact() const;
    [[nodiscard]] int columnWidth() const;
    [[nodiscard]] bool filterFits() const;
    void showMenu(QWidget* anchor, const QJsonObject& team);
    // Sends a command under `what` (TeamCommands): nothing while the same one is pending.
    void send(const QString& what, const QString& source, const QString& type, QJsonObject payload);
    [[nodiscard]] QString commandKey(const QString& what) const;

    TeamDirectory* teams_;
    QString teamId_;
    QString repository_;
    QString filter_;
    QJsonObject planningStartFence_;
    QJsonObject deferredPlanningTarget_;
    // The newest page of Updates from team.get, then the older pages the user asked for.
    QJsonArray updates_;
    QJsonArray olderUpdates_;
    bool newestHaveMore_{false};
    bool olderHaveMore_{false};
    bool olderPending_{false};
    // The team the content was built from; empty for the page without a team.
    QJsonObject shown_;
    // The sections' boxes, null on the page without a team, and what each was built from.
    std::array<QWidget*, kSections> sections_{};
    std::array<QJsonValue, kSections> inputs_;
    std::array<int, kSections> builds_{};
    bool followPending_{false};
    // The team as it was when the Updates were last read: team.get only after it changes.
    QJsonObject readFor_;
    QScrollArea* scroll_;
    QTabWidget* pullRequestsTabs_{nullptr};
    PullRequestsPane* pullRequestsPane_{nullptr};
    bool hasOpenPullRequests_{false};
    // What the page was last built for.
    bool shownReadOnly_{false};
    QWidget* content_{nullptr};
    // The column of sections, centred in content_.
    QWidget* column_{nullptr};
    QVBoxLayout* layout_{nullptr};
    QTableWidget* tasks_{nullptr};
    team_page::TaskRows* taskRows_{nullptr};
    team_page::Text* taskHint_{nullptr};
    // What the last rebuild laid out for; a resize across either rebuilds.
    bool roomy_{false};
    // The goal stays open across rebuilds once the user opened it.
    bool goalExpanded_{false};
    // What team.planning.overview last answered, the team revision it was read for, and the
    // one being read.
    QJsonObject planningView_;
    QString planningViewKey_;
    QString planningViewReading_;
    bool planningViewFailed_{false};
    // The round whose documents the user unfolded.
    qint64 planningDocumentsRound_{0};
    PlanFilter planFilter_;
    // T-55: the written answers being typed, by decision id, and the one to focus once built.
    // The cursor and the selection are kept with the text: a rebuild makes a new field.
    struct DecisionDraft {
        QString text;
        int anchor{-1};
        int position{-1};
    };
    QHash<QString, DecisionDraft> decisionDrafts_;
    QStringList openDecisionIds_;
    QVariantMap pendingDecisionAnswers_;
    QTimer* decisionSaveTimer_;
    QPointer<faifo::Button> decisionSubmit_;
    // A rebuild waits while a written answer is mid-composition in an input method.
    bool rebuildDeferred_{false};
    [[nodiscard]] bool composingDraft() const;
    QString focusDraft_;
    // The written answer just opened: it takes the keyboard when the rebuild ends.
    QPointer<QWidget> draftFocus_;
    team_goal::ConversationDirectory conversations_;
    bool compact_{false};
    bool segmented_{true};
    int segmentedWidth_{0};
    bool readPending_{false};
    // team.storage.get's last answer; empty when the daemon has none.
    QJsonObject storage_;
    bool storagePending_{false};
    // An event said the storage moved while an answer was on its way: read it again after.
    bool storageStale_{false};
    // T-62: "Remove all…" is running, and what its last run did (kept until the next one).
    bool removingAll_{false};
    std::optional<team_storage::Outcome> removalOutcome_;
    QString storageTasks_{QStringLiteral("-")};
};

} // namespace faifocode
