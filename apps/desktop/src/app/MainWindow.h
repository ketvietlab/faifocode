#pragma once

#include "app/AppearanceSettings.h"
#include "app/ConversationViewLayout.h"
#include "app/WindowMachine.h"
#include "attention/AttentionBoard.h"
#include "core/Document.h"
#include "editor/EditorViewOptions.h"
#include "git/GitTypes.h"
#include "teams/SidebarAgentChange.h"
#include "teams/SidebarBulkActions.h"
#include "workspace/ActivityBar.h"
#include "workspace/NavigationPanelWidth.h"
#include "workspace/WorkspaceFileIndex.h"
#include "workspace/WorkspaceSearch.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QJsonObject>
#include <QKeySequence>
#include <QList>
#include <QMainWindow>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QThreadPool>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

class QCloseEvent;

namespace faifo {
class Dialog;
}
namespace faifocode {
class LinuxMachines;
}
class QEvent;
class QShortcut;
class QUrl;
class QAction;
class QLabel;
class QMenu;
class QPoint;
class QSplitter;
class QString;
class QTabWidget;
class QThread;
class QTimer;
class QToolButton;
class QVariant;

namespace faifocode::remote {
class DaemonClient;
}

namespace faifocode {

class DocumentFormatControls;
class MachineFileSystem;
class MachineWatch;
class MachineSearch;
class MachineSearchMatcher;

class QuickOpenPopup;
class SearchPanel;
struct SearchOptions;

class EditorSplitPane;
class EditorWidget;
class ImageView;
class LspDefinitionClient;
class SymbolIndex;
class AgentWorktreeCreator;
namespace browser {
class BrowserTabs;
} // namespace browser
class AgentSessionManager;
class AgentWorkspaceView;
class TitleBand;
class OneBandHeader;
class FindReplaceBar;
class MachineCatalog;
class MachineComposition;
class ExplorerPanel;
class GitChangesPanel;
class GitService;
class MarkdownPreviewPane;
class TerminalPanel;
class MachineTerminals;
namespace terminal_attachment {
struct Content;
}
class ThemeManager;
class AtlasIndex;
class MachineAtlasResults;
class AtlasTab;
class AtlasBuilderTab;
class AtlasConversationPanel;
class RemoteControlView;
class SettingsDialog;
class SettingsWorkspacePage;
class SidebarRepositoryList;
class TeamDirectory;
class TeamPage;
namespace attention {
class Page;
}
class WorkspacePullRequestFeed;
class ScheduleWindows;
class WorkbenchHost;
class ComposerSchedule;
struct AtlasDescriptor;

class MainWindow final : public QMainWindow {
    Q_OBJECT

  public:
    // Shows the app's one set of Linux machines (ADR 0119) in this window: its picker,
    // MachineSelection and Connections read from `machines`, which main() owns, attaches and
    // starts once, so the picker lists them before Connections is opened. Windows that are not
    // given a set (tests) make their own when Connections opens.
    void useLinuxMachines(LinuxMachines* machines);
    explicit MainWindow(ThemeManager& theme, QWidget* parent = nullptr);
    // ADR 0144: a window that belongs to `machine` for its whole life. A Linux machine's window
    // shows the same workbench over that machine's daemon and never reads This Mac's disk,
    // processes or daemon; what has not moved to the machine yet is disabled with the reason.
    MainWindow(ThemeManager& theme, WindowMachine machine, QWidget* parent = nullptr);
    // A workbench in another window, which it reaches only through `host`. `built` is called
    // before the workbench asks its host for anything.
    MainWindow(ThemeManager& theme, WindowMachine machine, WorkbenchHost& host, QWidget* parent,
               const std::function<void(MainWindow*)>& built);
    // Every workbench there is, in any window.
    [[nodiscard]] static QList<MainWindow*> all();
    // The workbench `widget` is in, or null.
    [[nodiscard]] static MainWindow* containing(QWidget* widget);
    [[nodiscard]] WorkbenchHost& host() const { return *host_; }
    // Brings this workbench, and its window, to the front.
    void bringToFront();
    // From the window: whether this workbench is the one shown, and what the window's state was.
    void frontChanged(bool inFront);
    void windowStateChanged(Qt::WindowStates previous);
    [[nodiscard]] const WindowMachine& windowMachine() const { return machine_; }
    // The open folder, empty when there is none.
    [[nodiscard]] const QString& workspaceRoot() const { return workspaceRoot_; }
    // Brings the workbench of a machine to the front, in whichever window holds it, and returns
    // it; null for a machine without one. The app's registry sets it.
    using MachineRouter = std::function<MainWindow*(const QString& machineId)>;
    void setMachineRouter(MachineRouter router) { machineRouter_ = std::move(router); }
    // specs/003: the catalogs the app's window lists its Relay machines from.
    using RelayCatalogs = std::function<const MachineCatalog*(const QString& machineId)>;
    void setRelayCatalogs(RelayCatalogs catalogs) { relayCatalogs_ = std::move(catalogs); }
    // The conversation of `machineId` this workbench shows; empty when it shows none.
    [[nodiscard]] QString openRelaySession(const QString& machineId) const;
    // Connections, as its button in the sidebar opens it.
    void showConnections() { setRemoteWorkspaceVisible(true); }
    // The machine has a new id or name and the connection is the same one.
    void machineChanged(const QString& machineId, const QString& name);
    // The picker's choice. ADR 0119: a remote machine is composed through its MachineBackend
    // (MainWindowMachine); one reached over SSH has a workbench of its own.
    void selectMachine(const QString& machineId);
    // Back to This Mac, for a picked machine that moved to a section of its own.
    void leavePickedMachine();
    ~MainWindow() override;

    void openFile(const QString& filePath);
    void openFileDiff(const QString& filePath);
    void openFolder(const QString& folderPath);
    bool restoreLastWorkspace();
    // What closing does about documents, without closing: asks about unsaved ones and keeps the
    // workspace state. False when the user cancelled.
    [[nodiscard]] bool confirmDocumentsBeforeQuit();
    void switchToWorktree(const QString& path);
    void setFileContextWorktree(const QString& path);
    void followConversationCheckout();
    // ADR 0119: the machines Connections registered and the one the picker selected.
    MachineComposition* machineComposition();
    // Opens the one Schedules window, selecting `scheduleId` when it is not empty.
    void showSchedules(const QString& scheduleId = {});
    void editSchedule(const QString& scheduleId);

  signals:
    // What this workbench shows of a Relay machine may have changed.
    void relayViewChanged();
    void newWindowRequested();
    void repositoryRequested(const QString& path);
    void repositoryFileRequested(const QString& filePath);
    void repositoryFileDiffRequested(const QString& filePath);
    void repositoryOpened(const QString& path);

  protected:
    void changeEvent(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

  private:
    struct NavigationLocation final {
        QPointer<EditorWidget> editor;
        QString filePath;
        qint64 position{0};
        int line{0};
    };
    enum class QuickOpenMode { Commands, Symbols, Definitions };

    void createActions();
    void showFileSpotlight();
    void showCommandPalette();
    void showGoToSymbol();
    QuickOpenPopup* ensureQuickOpen();
    [[nodiscard]] QString quickOpenStyleSheet() const;
    void activateQuickOpenItem(const QVariant& data);
    void refreshWorkspaceFileIndex(bool force);
    void finishWorkspaceFileIndex(const QString& root, const WorkspaceFileList& files);
    // How long a collected file list is reused before the tree is walked again.
    static constexpr qint64 workspaceFileListMaxAgeMs = 30 * 1000;
    [[nodiscard]] int workspaceFileLimit(const QString& root) const;
    [[nodiscard]] int fullWorkspaceFileLimit() const;
    // How `root` is remembered among the folders scanned in full.
    [[nodiscard]] QString fullScanKey(const QString& root) const;
    // The cached file list for `root`, empty when it is missing or too old to trust.
    [[nodiscard]] WorkspaceFileList cachedWorkspaceFiles(const QString& root) const;
    void askAboutFullWorkspaceScan(const QString& root);
    [[nodiscard]] NavigationLocation locationOf(EditorWidget* editor) const;
    [[nodiscard]] bool isLocationAvailable(const NavigationLocation& location) const;
    void trackNavigation(EditorWidget* editor);
    void pushNavigationLocation(const NavigationLocation& location);
    void navigateHistory(bool back);
    void restoreLocation(const NavigationLocation& location);
    void updateNavigationActions();
    void showSpotlight();
    void refreshAtlasIndex();
    void populateSpotlight();
    void openAtlasPicker();
    void showConversationAtlases();
    void editAtlasInFaifoCode(const AtlasDescriptor& atlas);
    void setAtlasWorkspaceVisible(bool visible);
    void setRemoteWorkspaceVisible(bool visible);
    // Leaves Connections for what it was opened over.
    void closeConnections();
    // Shows again what the window shows now, wherever it is by then.
    [[nodiscard]] std::function<void()> shownWorkspaceRestorer();
    void setMachineWorkspaceVisible(bool visible);
    // Creates the Connections page, hidden, with its SSH and Relay backends (ADR 0119).
    void ensureRemoteControl();
    void setSettingsWorkspaceVisible(bool visible);
    void hideUtilityWorkspaces();
    void setShellMode(ActivityBar::Mode mode);
    void closeAtlasTab(int index);
    void openAtlas(const AtlasDescriptor& atlas, AtlasTab* picker = nullptr);
    void updateAtlasActivity();
    AtlasTab* createAtlasTab();
    void openAtlasBuilder(AtlasTab* picker);
    void connectAtlasBuilder(AtlasBuilderTab* builder);
    void connectAtlasResults(AgentWorkspaceView* chat);
    void createNewDocument();
    void openDocument();
    void chooseFolder();
    bool saveCurrentDocument();
    bool saveCurrentDocumentAs();
    bool saveEditor(EditorWidget* editor, bool choosePath);
    bool maybeCloseEditor(EditorWidget* editor);
    bool closeTab(int index, bool createReplacement = true);
    void closeOtherTabs(int keepIndex);
    void closeAllTabs();
    void closeCurrentTab();
    void showTabContextMenu(const QPoint& position);
    void showEditorContextMenu(EditorWidget* editor, const QPoint& position);
    QAction* addMarkdownPreviewContextAction(QMenu& menu, EditorWidget* editor);
    void activateAdjacentTab(int offset);
    EditorWidget* createEditor();
    EditorWidget* currentEditor() const;
    // Agent workspace that Edit > Find / Find Next / Find Previous act on, or nullptr for the
    // editor find bar.
    AgentWorkspaceView* transcriptFindTarget() const;
    void configureTabCloseButton(int index, EditorWidget* editor);
    void configureTabCloseButton(int index, QWidget* tab, const QString& accessibleName);
    void updateTabTitle(EditorWidget* editor);
    void updateEditorActions();
    // The agent workspace (the main one or an embedded chat) containing `widget`. While it holds
    // focus, its transcript and composer take the Edit menu's commands (MainWindowAgent.cpp).
    static AgentWorkspaceView* agentWorkspaceContaining(QWidget* widget);
    bool enableAgentEditActions();
    bool forwardEditShortcut(QKeySequence::StandardKey key);
    void updateDocumentState();
    void activateCurrentTab();
    void enforceTabResourcePolicy();
    void rememberRecentFolder(const QString& path);
    void rebuildRecentFoldersMenu();
    void openFindBar(bool replaceMode);
    // Moves the find bar under the editor area that is showing: main or agent detail.
    void placeFindBar();
    void findNext(bool backwards = false);
    void replaceCurrentMatch();
    void replaceAllMatches();
    bool saveAllDocuments();
    void reopenClosedTab();
    void rememberRecentFile(const QString& path);
    void rebuildRecentFilesMenu();
    [[nodiscard]] QList<EditorWidget*> openEditors() const;
    [[nodiscard]] SearchOptions searchOptions() const;
    void refreshMatchHighlights(bool updateCount = true);
    void clearMatchHighlights();
    void applyViewOptions(const EditorViewOptions& options);
    void goToLine();
    [[nodiscard]] EditorWidget* documentOwner() const;
    void openSplit(EditorWidget* source, Qt::Orientation orientation);
    void closeSplit();
    void focusOtherView();
    void setFullScreen(bool fullScreen);
    void setDistractionFree(bool enabled);
    void setCompactConversationWindow(bool enabled);
    // MainWindowChrome.cpp: the window without a title bar on macOS, and the sidebar toggle.
    static QList<MainWindow*>& workbenches();
    WorkbenchHost* host_{nullptr};
    bool sidebarInWindow_{false};
    bool inFront_{false};
    MainWindow(ThemeManager& theme, WindowMachine machine, WorkbenchHost* host, QWidget* parent,
               const std::function<void(MainWindow*)>& built);
    void setupWindowChrome();
    // A dialog that follows work that ran on, or that nothing was pressed for: it waits until
    // this workbench is in front (WorkbenchHost::ask).
    void ask(std::function<void()> question);
    void setSidebarOpen(bool open);
    // Shows or hides the sidebar, the band over the screens and the header's room for the
    // window buttons from the sidebar toggle, the compact window and distraction-free mode.
    void applySidebarVisibility();
    // The Windows layout: what reaches the top right makes room for the window buttons, and a
    // screen with no row of its own gets a band.
    void updateTopBand();
    [[nodiscard]] bool sidebarShown() const;
    void titleBandRequested(const QString& action);
    // MainWindowConversationViews.cpp: each conversation's Chat, Editor or Git view, from the
    // header's switch, View > Git/Editor/Chat View and Git > Source Control.
    void connectConversationViews();
    void installConversationViewActions(QMenu* viewMenu);
    [[nodiscard]] bool conversationViewsAvailable() const;
    // The view on screen: Chat outside Agent Workspace and in the compact window.
    [[nodiscard]] conversation_view::View conversationView() const;
    [[nodiscard]] QString conversationViewKey() const;
    // `fillEditor`: an Editor view with no content opens the first changed file.
    void showConversationView(conversation_view::View view, bool fillEditor = true);
    // Lays the workspace out for conversationView() and shows the header where it belongs.
    void applyConversationView();
    // Sizes the columns of the Editor and Git views (ConversationViewLayout).
    void layoutConversationView();
    void scheduleConversationViewLayout();
    void rememberConversationViewWidths();
    // Git > Source Control: the conversation's Git view where there is one; true when shown.
    bool showConversationSourceControl();
    // Quick search and Source Control: a file opens in the conversation's Editor view.
    void openFileInEditorView(const QString& filePath);
    SearchPanel* ensureSearchPanel();
    void setSearchPanelVisible(bool visible);
    void hideSearchPanel();
    void startWorkspaceSearch();
    void startWorkspaceSearch(const WorkspaceSearchOptions& options, bool definitionSearch);
    void applySearchPanelColors();
    // Ctrl/Cmd+click and F12: opens a file reference, or finds where a symbol is declared.
    void goToDefinition();
    void resolveDefinition(EditorWidget* editor, const QString& symbol, const QString& fileToken,
                           const QString& lineText, const QPoint& position);
    void resolveDefinitionByName(EditorWidget* editor, const QString& symbol,
                                 const QString& lineText);
    [[nodiscard]] QString resolveFileReference(EditorWidget* editor, const QString& token) const;
    bool openFileReference(EditorWidget* editor, const QString& fileToken);
    // Follows `import { name } from "./module"` to the declaration inside that module.
    bool openImportedSymbol(EditorWidget* editor, const QString& symbol, const QString& lineText);
    [[nodiscard]] bool resolveDefinitionFromIndex(EditorWidget* editor, const QString& symbol);
    void openDefinitionLocation(const QString& path, int line, int column = -1);
    void finishDefinitionSearch();
    // Builds the symbol index for `root` in the background, if it is not there already.
    void startSymbolIndex(const QString& root);
    void clearSymbolIndex();
    void cancelWorkspaceSearch();
    void finishWorkspaceSearch(const WorkspaceSearchSummary& summary, bool cancelled);
    void replaceInWorkspace();
    void openSearchMatch(const QString& path, int line, int column, int length);
    [[nodiscard]] EditorWidget* openEditorForPath(const QString& path) const;
    void showSettings();
    void setupSidebarStorage();
    // Names the signed-in account on the sidebar identity button (ADR 0109).
    void setupSidebarAccount();
    [[nodiscard]] remote::DaemonClient* accountDaemon();
    // The daemon of the machine this window belongs to (ADR 0144): This Mac's, or the Linux
    // machine's. Null when that machine's connection is gone; never This Mac's instead.
    [[nodiscard]] remote::DaemonClient* windowDaemon();
    // ADR 0114 (#464): teams in the sidebar while the daemon advertises teams/1.
    void setupTeams();
    [[nodiscard]] std::function<void(const QString&, const QString&, const QString&, const QString&,
                                     const QString&, std::function<void(const QString&)>)>
    teamAgentSender();
    // Says why a Linux machine's teams cannot change now, and returns whether it did.
    bool refuseTeamChange();
    // The same for a change to its conversations, which the client would otherwise keep and send
    // once the machine is back.
    bool refuseWhileMachineAway();
    void setupSchedules();
    // Takes the members of the repository's teams out of `conversations`, into their folders.
    // `teams` is TeamDirectory::sidebarTeamsByRepository(), read once per sidebar refresh.
    [[nodiscard]] QVector<SidebarTeam>
    takeSidebarTeams(const QString& repository, const QHash<QString, QList<QJsonObject>>& teams,
                     QHash<QString, QVariantList>& conversationsByRepository) const;
    // Each member conversation's role for the Agent Workspace header (#467).
    void updateTeamRoles();
    void actOnOwnerPlanning(const QString& action, const QString& teamId, const QString& roundId,
                            qint64 revision, const QString& taskId);
    void showTeamMenu(const QString& teamId);
    void openTeam(const QString& teamId);
    // #466: the team page in the workspace, or the empty page of a repository without one.
    void showTeamPage(const QString& teamId, const QString& repository);
    void openTeamMember(const QString& sessionId);
    // A goal's `@agent/<number>` mention, from the team page.
    void openConversationNumber(const QString& number);
    void openTeamTask(const QString& teamId, const QString& taskId);
    void joinTeam(const QString& teamId, const QString& sessionId);
    void leaveTeam(const QString& teamId, const QString& sessionId);
    void handOverTeamLeader(const QString& teamId);
    void deleteTeam(const QString& teamId);
    // Change Agent, Archive and Delete on a sidebar selection of two or more
    // (MainWindowBulkActions.cpp).
    void showSidebarSelectionMenu(const QVariantList& conversations, const QStringList& teamIds);
    [[nodiscard]] AgentChangeSelection
    sidebarAgentChangeSelection(const QVariantList& conversations,
                                const QStringList& teamIds) const;
    void showSidebarAgentChange(const QVariantList& conversations, const QStringList& teamIds);
    void runSidebarBulkAction(const QVariantList& conversations, const QStringList& teamIds,
                              BulkAction action);
    void applySidebarBulkPlan(const BulkPlan& plan, const QList<BulkWorktree>& worktrees,
                              bool discardChanges);
    void setTeamRemovalHidden(const QStringList& teams,
                              const QList<QPair<QString, QString>>& conversations, bool hidden);
    void removeSidebarBulkWorktrees(const QList<BulkWorktree>& worktrees, bool discardChanges);
    void reportSidebarBulkAction(const BulkPlan& plan, int failed);
    void showNewTeamDialog(const QString& repository);
    void showAddTeamMemberDialog(const QString& teamId);
    void showAddTeamReviewerDialog(const QString& teamId);
    void showTeamProviderDialog(const QString& teamId);
    // The conversation menu's team entries; true when `chosen` was one of them.
    bool handleConversationTeamAction(QAction* chosen, const QString& sessionId);
    [[nodiscard]] QString conversationSessionId(const QString& worktreePath,
                                                const QString& conversationId) const;
    void showUpdateSettings();
    // Opens Settings on a section; an empty id keeps the section it shows.
    void showSettingsSection(const QString& id);
    // Opens Sparkle's check (and any pending update); without a configured feed, Settings →
    // Updates.
    void checkForUpdates();
    void applyAppearanceToSurfaces();
    void applyAppearanceSettings(const AppearanceSettings& settings);
    void applyThemeToEditors();
    MarkdownPreviewPane* ensureMarkdownPreview();
    void setMarkdownPreviewVisible(bool visible);
    void updateMarkdownPreview();
    TerminalPanel* ensureTerminal();
    void applyTerminalTypography(TerminalPanel* terminal);
    QTabWidget* ensureAgentDetailTabs();
    // In a machine window, `terminalId` names a shell already running there.
    TerminalPanel* openAgentTerminalTab(const QString& directory = {},
                                        const QString& terminalId = {});
    void showTerminalPanel();
    // MainWindowTerminalSend.cpp: Send to Agent in the menus of a terminal.
    void offerTerminalText(TerminalPanel* terminal);
    void pickConversationForTerminalText(const terminal_attachment::Content& content);
    void attachTerminalText(const QString& number, const terminal_attachment::Content& content);
    // A machine window whose connection is not up. Never true for This Mac.
    [[nodiscard]] bool machineIsOffline() const;
    // ADR 0106: one Report tab that follows the active conversation (MainWindowWorkReport.cpp).
    void connectAgentWorkReport();
    // MainWindowBrowserTabs.cpp: tabs for the pages of the selected conversation's agent, once the
    // user asks to see them. Never in a machine window.
    void connectAgentBrowserTabs();
    void connectBrowserWindowSettings();
    void openAgentWorkReportTab();
    void openAgentPullRequestsTab();
    void syncPullRequestScope();
    void openAgentChangesTab();
    void installAgentDetailActions();
    void hideAgentDetailPane();
    void refreshAgentChanges();
    void refreshAgentWorkReport(bool force);
    void closeAgentDetailTab(int index);
    void closeOtherAgentDetailTabs(int keepIndex);
    void closeAllAgentDetailTabs();
    void showAgentDetailTabContextMenu(const QPoint& position);
    void updateAgentDetailTabs();
    bool showAgentFile(const QString& filePath);
    // Returns false when the file should open as text instead.
    bool openImageTab(const QString& absolutePath);
    [[nodiscard]] bool opensAsImage(const QString& absolutePath) const;
    // Null when the image did not load: the user was told why, or *openAsText is set.
    ImageView* loadImageView(const QString& absolutePath, bool* openAsText);
    void reloadImageView(ImageView* view);
    bool showAgentDiff(const QString& filePath, GitDiffMode mode, const QString& diff);
    void setTerminalVisible(bool visible);
    // Type in Terminal (#170): opens a terminal with `command` typed for the user to run.
    void typeInTerminal(const QString& command);
    void focusTerminal();
    void ensureAgentWorkspace();
    // The conversation sessions a dialog needs, without opening the agent pane outside its mode.
    void ensureAgentSessions();
    void syncAgentWorkspaceContext(bool loadTranscript);
    // The worktree whose current conversation is on screen, in the Agent Workspace or an Atlas
    // tab; empty while another page covers it.
    [[nodiscard]] QString shownConversationWorktree() const;
    void markShownConversationSeen();
    void markSeenWhenShown(QWidget* transcript);
    void createAgentWorktree();
    // Create worktree… in a conversation's picker: creates in `repository` and moves that
    // conversation to it, checked against the picker's context `revision`.
    void createConversationWorktree(const QString& repository, qint64 revision);
    void moveConversationToCreatedWorktree(const QString& worktreePath, const QString& branch);
    void startNewAgentConversation();
    [[nodiscard]] QString primaryWorktreePath() const;
    void showAgentWorktreeContextMenu(const QString& path);
    void showWorktreeMenu(const QString& path, const QPoint& globalPosition);
    // Set up or test… the worktree the open conversation works in, or that of its setup job
    // `taskId`, which it may have left since.
    void showWorktreeSetup(const QString& taskId = {});
    void showAgentConversationContextMenu(const QString& worktreePath,
                                          const QString& conversationId);
    void changeAgentConversationWorktree(const QString& worktreePath,
                                         const QString& conversationId);
    void renameAgentConversation(const QString& worktreePath, const QString& conversationId);
    void archiveAgentConversation(const QString& worktreePath, const QString& conversationId);
    void forkAgentConversation(const QString& worktreePath, const QString& conversationId);
    void deleteAgentConversation(const QString& worktreePath, const QString& conversationId);
    void clearPendingWorktreeDeletion();
    void removeNextPendingLinkedWorktree();
    // Empty when nothing in this window blocks removing the linked worktree `target`
    // (canonical); otherwise every reason, separated by "; ". Both deletion paths use it.
    [[nodiscard]] QString worktreeRemovalBlocker(const QString& target) const;
    bool archiveWorktree(const QString& path);
    bool restoreArchivedWorktree(const QString& path);
    [[nodiscard]] QVariantList archivedWorktrees() const;
    void setAgentWorkspaceVisible(bool visible);
    void refreshAgentWorktrees();
    void scheduleSidebarRefresh(bool repositoriesChanged = false);
    void refreshSidebarRepositories();
    void setupRepositoryRemoval();
    void setupMachineRepositoryRemoval();
    // The daemon whose repositories the sidebar lists: the machine's in a machine window. Null
    // when that machine is gone.
    [[nodiscard]] remote::DaemonClient* repositoryDaemon();
    void removeSidebarRepository(const QString& path);
    void setRepositoryRemovalPending(const QString& path, bool pending);
    void restoreSidebarRepository(const QString& path);
    void openWorkspaceFolder(const QString& folderPath, bool explicitlyOpened);
    void openSidebarConversation(const QString& worktreePath, const QString& conversationId);
    [[nodiscard]] QString sidebarRepositoryForPath(const QString& path);
    [[nodiscard]] QString activeSidebarRepository() const;
    ExplorerPanel* ensureExplorer();
    void setExplorerVisible(bool visible);
    void focusExplorer();
    GitChangesPanel* ensureGitChanges();
    void setSourceControlVisible(bool visible);
    void requestCurrentFileDiff();
    void openTranscriptFile(const QString& path, bool diff);
    // A link clicked in an agent transcript: a path, `path:line`, or a URL.
    void openTranscriptLink(const QString& link, bool diff);
    void openRecordedTranscriptLink(const QString& link, qint64 cursor);
    void openResolvedTranscriptFile(const QString& path, int line, bool followFileContext);
    void openTranscriptUrl(const QUrl& url);
    // The same for a machine window (MainWindowMachineLinks.cpp).
    [[nodiscard]] QStringList machineWorktrees() const;
    void openMachineTranscriptLink(const QString& link, bool diff);
    void openMachineRecordedFile(const QJsonObject& resolved, int line);
    void openMachineFile(const QString& path, int line, bool followFileContext);
    void openMachineCheckoutFile(const QString& path, bool diff);
    void requestFileDiff(const QString& filePath, GitDiffMode mode = GitDiffMode::Combined);
    void showDiff(const QString& filePath, GitDiffMode mode, const QString& diff);
    void updateGitSnapshot(const GitSnapshot& snapshot);
    void updateWorktrees(const QVector<GitWorktree>& worktrees);
    void prioritizeWorktree(QVector<GitWorktree>& worktrees) const;
    void rebuildWorktreeMenu();
    void updateGitActions();
    void rememberActiveFileForWorktree();
    [[nodiscard]] QString currentWorkspaceRelativeFile() const;
    void saveWorkspaceState() const;
    void restoreWorkspaceState();
    [[nodiscard]] QString workspaceStateKey() const;

    ThemeManager& theme_;
    AtlasIndex* atlasIndex_{nullptr};
    AppearanceSettings appearanceSettings_;
    EditorViewOptions viewOptions_;
    ActivityBar* activityBar_{nullptr};
    // The destination this workbench is on; the sidebar lights it only while in front.
    ActivityBar::Mode shellMode_{ActivityBar::Mode::Explorer};
    QSplitter* mainSplit_{nullptr};
    QSplitter* workspaceSplit_{nullptr};
    QSplitter* editorSplit_{nullptr};
    QTabWidget* tabs_{nullptr};
    QWidget* editorPane_{nullptr};
    FindReplaceBar* findBar_{nullptr};
    QLabel* cursorPositionLabel_{nullptr};
    QLabel* documentStateLabel_{nullptr};
    DocumentFormatControls* format_{nullptr};
    SearchPanel* searchPanel_{nullptr};
    QAction* searchPanelAction_{nullptr};
    QPointer<QThread> searchThread_;
    std::shared_ptr<std::atomic_bool> searchCancelled_;
    quint64 searchGeneration_{0};
    WorkspaceSearchOptions lastSearchOptions_;
    QToolButton* gitButton_{nullptr};
    QAction* undoAction_{nullptr};
    QAction* redoAction_{nullptr};
    QAction* cutAction_{nullptr};
    QAction* copyAction_{nullptr};
    QAction* pasteAction_{nullptr};
    QAction* deleteAction_{nullptr};
    QAction* selectAllAction_{nullptr};
    QAction* explorerAction_{nullptr};
    QAction* sourceControlAction_{nullptr};
    QAction* agentWorkspaceAction_{nullptr};
    QAction* markdownPreviewAction_{nullptr};
    QAction* terminalAction_{nullptr};
    QAction* remoteControlAction_{nullptr};
    QAction* schedulesAction_{nullptr};
    QAction* viewDiffAction_{nullptr};
    QMenu* gitMenu_{nullptr};
    QMenu* worktreeMenu_{nullptr};
    QMenu* recentFoldersMenu_{nullptr};
    QMenu* recentFilesMenu_{nullptr};
    QAction* reopenClosedTabAction_{nullptr};
    QTimer* highlightTimer_{nullptr};
    QStringList closedFilePaths_;
    QSplitter* documentSplit_{nullptr};
    EditorSplitPane* splitPane_{nullptr};
    EditorWidget* splitEditor_{nullptr};
    EditorWidget* splitSource_{nullptr};
    QAction* closeSplitAction_{nullptr};
    QAction* fullScreenAction_{nullptr};
    QAction* distractionFreeAction_{nullptr};
    QShortcut* exitFullScreenShortcut_{nullptr};
    struct DistractionFreeRestore final {
        bool explorer{false};
        bool search{false};
        bool sourceControl{false};
        bool terminal{false};
        bool markdownPreview{false};
        bool fullScreen{false};
        bool statusBar{false};
    } distractionFreeRestore_;
    bool splitFocused_{false};
    bool distractionFree_{false};
    QuickOpenPopup* quickOpen_{nullptr};
    QuickOpenMode quickOpenMode_{QuickOpenMode::Commands};
    QAction* commandPaletteAction_{nullptr};
    QAction* backAction_{nullptr};
    QAction* forwardAction_{nullptr};
    QList<QPointer<QAction>> paletteActions_;
    QPointer<EditorWidget> symbolEditor_;
    QStringList workspaceFiles_;
    QStringList declinedFullScanRoots_;
    QString workspaceFilesRoot_;
    qint64 workspaceFilesIndexedAt_{0};
    bool workspaceFilesTruncated_{false};
    bool workspaceIndexing_{false};
    LspDefinitionClient* lspDefinitions_{nullptr};
    std::unique_ptr<SymbolIndex> symbolIndex_;
    QPointer<QThread> symbolIndexThread_;
    std::shared_ptr<std::atomic_bool> symbolIndexCancelled_;
    QTimer* symbolIndexIdleTimer_{nullptr};
    QList<WorkspaceSearchFileResult> definitionResults_;
    QString definitionSymbol_;
    QString definitionPattern_;
    bool definitionSearch_{false};
    QAction* goToDefinitionAction_{nullptr};
    QPointer<QThread> workspaceIndexThread_;
    std::shared_ptr<std::atomic_bool> workspaceIndexCancelled_;
    QList<NavigationLocation> backLocations_;
    QList<NavigationLocation> forwardLocations_;
    NavigationLocation lastLocation_;
    bool restoringNavigation_{false};
    ExplorerPanel* explorer_{nullptr};
    // Shared by the Explorer and Source Control columns.
    NavigationPanelWidth navigationWidth_;
    GitChangesPanel* gitChanges_{nullptr};
    MarkdownPreviewPane* markdownPreview_{nullptr};
    TerminalPanel* terminal_{nullptr};
    // Holds agentDetailTabs_ and, while one of its editors is searched, the find bar.
    QWidget* agentDetailPane_{nullptr};
    QTabWidget* agentDetailTabs_{nullptr};
    browser::BrowserTabs* browserTabs_{nullptr};
    // Hide content pane keeps its tabs; the next opener shows it again.
    bool agentDetailPaneHidden_{false};
    // Whether the pane was last laid out as shown, and its share of the workspace width; the
    // split is resized only when the pane appears, so a width the user drags to stays.
    bool agentDetailPaneShown_{false};
    double agentDetailPaneShare_{0.45};
    QPointer<AtlasConversationPanel> conversationAtlasPanel_;
    QTabWidget* atlasTabs_{nullptr};
    RemoteControlView* remoteControl_{nullptr};
    QPointer<LinuxMachines> sharedLinuxMachines_;
    remote::DaemonClient* accountDaemon_{nullptr};
    TeamDirectory* teams_{nullptr};
    ScheduleWindows* schedules_{nullptr};
    ComposerSchedule* composerSchedule_{nullptr};
    void attachComposerSchedule();
    QPointer<TeamPage> teamPage_;
    QPointer<attention::Page> attentionPage_;
    // The picked machine this window reports to Attention; empty while This Mac is picked.
    QString attentionMachineId_;
    // The pull request opened from Attention and the feed scope that should list it; empty once
    // it was shown or the user went elsewhere.
    QString attentionPullRequest_;
    QString attentionPullRequestScope_;
    WorkspacePullRequestFeed* pullRequestFeed_{nullptr};
    QString selectedMachineId_{QStringLiteral("local")};
    // ADR 0144: the machine this window belongs to, and how it opens another machine's window.
    WindowMachine machine_;
    MachineRouter machineRouter_;
    RelayCatalogs relayCatalogs_;
    // The list of this workbench's machine in the sidebar, which a window may share with other
    // workbenches.
    [[nodiscard]] SidebarRepositoryList* sidebarList() const;
    // Whether a row or heading with this machine id is this workbench's to handle. A machine of
    // the picker without a section of its own shows in this computer's.
    [[nodiscard]] bool ownsSidebarId(const QString& machineId) const;
    void connectSidebar();
    void startSidebarConversation(const QString& repositoryPath);
    void syncSidebarOpen();
    [[nodiscard]] bool attentionShown() const;
    // Reads the storage size again for the sidebar's banner, which shows one machine's.
    std::function<void()> refreshStorageNotice_;
    // In a machine window, says that `surface` is not available there yet and returns true;
    // returns false in a This Mac window.
    void selectMachineGitWorktree(const QString& path);
    // MainWindowMachineWorktrees.cpp: branches and new worktrees of the machine's repositories,
    // all answered by its daemon (`git.worktrees/1`).
    void setupMachineWorktrees();
    [[nodiscard]] QString machineWorktreesUnavailableReason() const;
    [[nodiscard]] std::function<void(const QString& root,
                                     std::function<void(const QByteArray&, bool)>)>
    machineBranchSource();
    [[nodiscard]] QString machineRepositoryOf(const QString& worktree) const;
    void withMachineWorktree(const QString& path, const QString& repository,
                             std::function<void(const QString& path)> then);
    // MainWindowMachineTerminal.cpp: the terminal through the machine's daemon.
    void setupMachineTerminal();
    [[nodiscard]] bool machineTerminalOpens();
    // In a tab of its own. With a `terminalId` it shows that shell, otherwise a new one.
    void openMachineTerminal(const QString& directory, const QString& terminalId = {});
    MachineTerminals* machineTerminals_{nullptr};
    [[nodiscard]] QString machineGitUnavailableReason() const;
    // MainWindowMachineDiff.cpp: the diff this window waits for. When the connection is lost, it
    // is asked for once more after the machine is back, unless the user went elsewhere.
    struct DiffScreen final {
        ActivityBar::Mode mode{};
        QString checkout;
        QString conversation; // Empty outside the Agent Workspace.
        QPointer<QWidget> tab;
        bool operator==(const DiffScreen&) const = default;
    };
    struct MachineDiff final {
        QString path;
        GitDiffMode mode{GitDiffMode::Combined};
        DiffScreen screen;
        QString message; // What the status bar says about it.
        bool lost{false};
        bool again{false};
    };
    [[nodiscard]] DiffScreen shownDiffScreen() const;
    void awaitMachineDiff(const QString& path, GitDiffMode mode);
    void forgetMachineDiff();
    void machineDiffFailed(const QString& reason);
    void machineDiffLost();
    // A conversation of a machine that is away can be read but not changed (AS-014).
    void updateAgentAvailable();
    void reloadMachineDiff();
    std::optional<MachineDiff> machineDiff_;
    // MainWindowMachineSearch.cpp: Search and Quick Open through the machine's daemon. The
    // reason they are unavailable now, empty when they work and in a This Mac window.
    [[nodiscard]] QString machineSearchUnavailableReason() const;
    void startMachineSearch(const QString& root, const WorkspaceSearchOptions& options,
                            const QRegularExpression& expression,
                            const QHash<QString, QString>& openBuffers);
    void listMachineFiles(const QString& root);
    // The window shows another folder: what was found or is still arriving belongs to the last.
    void resetMachineSearch();
    [[nodiscard]] QString gitPathForWindow(const QString& path) const;
    // Whether the Agent Workspace shows this worktree, by the window's own reading of paths.
    [[nodiscard]] bool showsWorktree(const QString& path) const;
    // Asks where the shown conversation's agent runs. A machine's window says so when no answer
    // comes, and asks again when the machine is back.
    void readExecutionCheckout(const QString& path);
    // The shown conversation moved: the questions about where it was before end here.
    void executionCheckoutMoving(qint64 revision);
    // The shown conversation moved and the machine refused, with this code, to say where to. Only
    // the refusal of the newest question decides whether to ask again; answers come in any order.
    void executionCheckoutMoved(const QString& path, qint64 revision, const QString& errorCode);
    void askExecutionCheckout(const QString& path, quint64 read, QDeadlineTimer deadline);
    void executionCheckoutRefused(const QString& path, quint64 read, QDeadlineTimer deadline,
                                  const QString& errorCode);
    void executionCheckoutUnanswered(quint64 read);
    void limitExecutionCheckoutWait(quint64 read);
    void retryExecutionCheckout();
    quint64 executionCheckoutRead_{0};
    // The last move of a shown conversation, and the read its question belongs to.
    qint64 executionCheckoutMoveRevision_{0};
    quint64 executionCheckoutMoveRead_{0};
    bool refuseOnMachine(const QString& surface, const QString& reason = {});
    // A machine window's sidebar: its repositories from the machine's daemon (workspace.list),
    // grouped by repository_path, and the repository of each listed worktree.
    QStringList machineRepositories_;
    bool machineRepositoriesRead_{false};
    QHash<QString, QString> machineRepositoryByWorktree_;
    // The same for repositories taken off the machine's list, which names their worktrees no more.
    QHash<QString, QString> removedMachineWorktrees_;
    [[nodiscard]] bool machineFolderRemoved(const QString& folder) const;
    // The repository just added on the machine, opened once the list has it.
    QString pendingMachineRepository_;
    void refreshMachineRepositories();
    void closeMachineRepository();
    void refreshMachineSidebar();
    // MainWindowAttention.cpp: the window reports its rows to the app's Attention board and
    // shows the board's page as a utility workspace.
    void setupAttention();
    void followAttentionSource();
    void leaveAttention();
    void presentAttention();
    void publishAttention(const QVector<SidebarRepository>& repositories);
    [[nodiscard]] attention::Board::Actions attentionActions();
    void answerAttentionDecision(const QString& teamId, const QString& decisionId,
                                 const QString& answer, attention::Board::Done done);
    [[nodiscard]] bool sectionViaRelay(const QString& machineId) const;
    // A row of this computer or of a Relay machine was used: this workbench shows that machine.
    void frontSidebarMachine(const QString& machineId);
    void publishPickedMachine(const QVector<SidebarRepository>& repositories);
    void showAttention(const QString& machineId, const QString& repository);
    void hideAttention();
    void openAttention(const attention::Board::Destination& destination);
    void openAttentionSurface(const attention::Board::Destination& destination);
    void revealAttention(const attention::Board::Destination& destination);
    // Tells the board once the pull request opened from Attention is listed in the scope it was
    // opened in. Its rows arrive later; a list without it leaves the pull request unread.
    void settleAttentionPullRequest();
    [[nodiscard]] const WorkspacePullRequest* attentionPullRequestRow() const;
    // The machine whose repositories the sidebar lists.
    [[nodiscard]] QString sidebarMachineId() const;
    // Asks for a Git checkout's path on the machine and registers it with the machine's daemon
    // (workspace.register), which checks it is the root of a checkout.
    void addMachineRepository();
    void setupMachineWindow();
    // ADR 0144 phase 3: the machine's files, for the Explorer and every editor of this window;
    // null in a This Mac window.
    MachineFileSystem* machineFiles_{nullptr};
    // MainWindowMachineWatch.cpp: what this window shows, watched on the machine, and the open
    // files still to be read again.
    MachineWatch* machineWatch_{nullptr};
    QTimer* machineWatchTimer_{nullptr};
    QTimer* machineFileTimer_{nullptr};
    QSet<QString> machineChangedFiles_;
    void setupMachineWatch();
    // MainWindowMachineAtlas.cpp: the machine's Atlas bundles, found through its daemon and shown
    // from copies on this computer. The reason they are unavailable now, empty when they work
    // and in a This Mac window.
    [[nodiscard]] QString machineAtlasUnavailableReason() const;
    void setupMachineAtlas();
    void followMachineAtlases();
    void watchMachineAtlases();
    MachineAtlasResults* machineAtlasResults_{nullptr};
    // Whether changes on the machine are reported in this connection.
    bool machineWatchLimited_{false};
    void updateMachineWatch();
    void refreshNextMachineFile();
    // Coming back to the application reads the files that changed meanwhile. One reading of open
    // files runs at a time, for this and for the machine's notices: each waits for the machine
    // in an event loop.
    QTimer* openFilesTimer_{nullptr};
    bool readingOpenFiles_{false};
    bool openFilesDue_{false};
    void refreshOpenFiles();
    void finishReadingOpenFiles();
    [[nodiscard]] QList<EditorWidget*> machineEditors() const;
    [[nodiscard]] QList<ImageView*> machineImageViews() const;
    MachineSearch* machineTextSearch_{nullptr};
    MachineSearchMatcher* machineMatcher_{nullptr};
    MachineSearch* machineFileList_{nullptr};
    quint64 machineFileGeneration_{0};
    // Asks for the absolute path on the machine to save a file at; empty when cancelled.
    [[nodiscard]] QString askMachineSavePath(const QString& suggested);
    MachineComposition* machines_{nullptr};
    // The Create worktree card asked to open Agent Workspace on what it creates.
    bool openCreatedWorktree_{false};
    // Settings is a modal dialog over the window; settingsWorkspace_ is its body.
    QPointer<faifo::Dialog> settingsModal_;
    SettingsWorkspacePage* settingsWorkspace_{nullptr};
    SettingsDialog* settingsDialog_{nullptr};
    AgentWorktreeCreator* agentWorktreeCreator_{nullptr};
    AgentWorkspaceView* agentWorkspace_{nullptr};
    AgentSessionManager* agentManager_{nullptr};
    GitService* git_{nullptr};
    GitSnapshot gitSnapshot_;
    QVector<GitWorktree> worktrees_;
    QHash<QString, QString> activeFileByWorktree_;
    QString workspaceRoot_;
    QString fileContextRoot_;
    QString pendingTranscriptDiff_;
    QString pendingTranscriptDiffRoot_;
    QString repositoryDisplayRoot_;
    QString promotedWorktreePath_;
    bool pendingConversationWorktree_{false};
    // The conversation whose picker asked for the worktree being created.
    QString pickerWorktreeAgentPath_;
    QString pickerWorktreeConversation_;
    qint64 pickerWorktreeRevision_{0};
    QString pendingDeleteConversationPath_;
    QStringList pendingDeleteWorktreePaths_;
    QHash<QString, QString> pendingDeleteWorktreeIdentities_;
    QString pendingDeleteWorktreeRepository_;
    QStringList pendingDeleteWorktreeSkipped_;
    QStringList sidebarRepositoryRoots_;
    QSet<QString> removedSidebarRepositories_;
    QSet<QString> pendingRepositoryRemovals_;
    // Rows the user confirmed for removal, hidden until the engine answers. Never saved: a
    // removal that did not happen shows them again. A conversation's own deletion is hidden by
    // AgentSessionManager; those here still wait for their team's.
    struct SidebarRemovals {
        QSet<QString> repositories;
        QSet<QString> teams;
        QSet<QString> conversations;
    };
    SidebarRemovals sidebarRemovals_;
    QSet<QString> explicitlyOpenedRepositories_;
    QHash<QString, QString> sidebarRepositoryByPath_;
    QSet<QString> sidebarRepositoryLookups_;
    bool sidebarRefreshPending_{false};
    bool sidebarRepositoriesStale_{true};
    std::uint64_t tabAccessSequence_{0};
    int agentTerminalSerial_{0};
    bool agentWorkspaceMode_{false};
    bool compactConversationWindow_{false};
    bool compactStatusVisible_{false};
    bool compactDetailsVisible_{false};
    QAction* compactConversationAction_{nullptr};
    // View > Hide Sidebar (⌃⌘S) and the toggle after the window buttons.
    QAction* sidebarAction_{nullptr};
    bool sidebarOpen_{true};
    // With the sidebar hidden, the band over every screen but the conversation, whose header
    // stands in for the title bar.
    TitleBand* productBand_{nullptr};
    // Both null outside the Windows layout.
    // Set in the menu layout only.
    OneBandHeader* header_{nullptr};
    // Each conversation's view other than Chat, by conversationViewKey(), for this session.
    QHash<QString, conversation_view::View> conversationViews_;
    QString conversationViewKey_;
    // The view workspaceSplit_ is laid out for; Chat outside Agent Workspace.
    conversation_view::View conversationViewShown_{conversation_view::View::Chat};
    // The Editor and Git columns the user dragged, for this window; opening files, switching
    // conversations and resizing keep them.
    conversation_view::DraggedWidths conversationViewWidths_;
    bool conversationViewLayoutPending_{false};
    QPointer<QWidget> conversationHeaderBar_;
    QList<QAction*> conversationViewActions_;
    // Diffs requested while the agent workspace is shown. Its status bar is hidden, so a
    // file with no uncommitted changes opens instead of reporting that nowhere visible.
    QSet<QString> agentDiffRequests_;
    bool atlasWorkspaceMode_{false};
    bool remoteWorkspaceMode_{false};
    std::function<void()> connectionsReturn_;
    // Settings is open over the window.
    bool settingsWorkspaceMode_{false};
    bool restoringWorkspaceState_{false};
    bool suppressWorkspaceRestore_{false};
    // The sidebar conversation a navigation is opening; activation publishes it directly.
    QString navigatingConversationId_;
    // Repository identity probes may touch Git and SQLite. Keep them owned by
    // the window so shutdown waits before QApplication and its SQL registry.
    QThreadPool repositoryLookupPool_;
};

} // namespace faifocode
