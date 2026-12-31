#pragma once

#include "agent/AgentMessageModel.h"
#include "agent/ProviderDisplay.h"
#include "agent/ReasoningHeading.h"
#include "agent/TerminalAttachment.h"
#include "agent/TranscriptCacheBudget.h"
#include "agent/TranscriptFileLinks.h"
#include "git/GitTypes.h"
#include "ui/Theme.h"

#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QKeySequence>
#include <QMap>
#include <QPointer>
#include <QSet>
#include <QSize>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QWidget>

#include <algorithm>
#include <functional>
#include <memory>

class QQuickView;
class QQuickItem;
class QProcess;
class QTimer;

namespace faifocode {

struct ThemePalette;
class MachineImages;
class MermaidRenderer;
class ConversationListModel;

class AgentWorkspaceView final : public QWidget {
    Q_OBJECT
    Q_PROPERTY(QString executionBranch MEMBER executionBranch_ NOTIFY executionBranchChanged)
    Q_PROPERTY(
        faifocode::AgentMessageModel* messageModel READ messageModel NOTIFY messageModelChanged)
    Q_PROPERTY(QVariantMap historyState READ historyState NOTIFY historyStateChanged)
    Q_PROPERTY(bool findActionsProvided READ findActionsProvided NOTIFY findActionsProvidedChanged)
    Q_PROPERTY(bool layoutTraceEnabled READ layoutTraceEnabled CONSTANT)
    Q_PROPERTY(int mermaidRevision READ mermaidRevision NOTIFY mermaidChanged)
    Q_PROPERTY(int pathStateRevision READ pathStateRevision NOTIFY pathStatesChanged)
    Q_PROPERTY(bool mermaidInstalling READ mermaidInstalling NOTIFY mermaidChanged)
    Q_PROPERTY(QString mermaidInstallError READ mermaidInstallError NOTIFY mermaidChanged)
    Q_PROPERTY(QVariantList worktrees READ worktrees NOTIFY worktreesChanged)
    Q_PROPERTY(QVariantList conversations READ conversations NOTIFY conversationsChanged)
    // The same conversations as a keyed model, so the sidebar keeps its rows across updates.
    Q_PROPERTY(QObject* conversationList READ conversationList CONSTANT)
    Q_PROPERTY(QString activePath READ activePath NOTIFY activePathChanged)
    Q_PROPERTY(int workingChangesRevision READ workingChangesRevision NOTIFY workingChangesChanged)
    Q_PROPERTY(QString repositoryName READ repositoryName WRITE setRepositoryName NOTIFY
                   repositoryNameChanged)
    Q_PROPERTY(QUrl messageBaseUrl READ messageBaseUrl NOTIFY messageBaseUrlChanged)
    Q_PROPERTY(bool onOtherMachine READ onOtherMachine NOTIFY messageBaseUrlChanged)
    Q_PROPERTY(int machineImageRevision READ machineImageRevision NOTIFY machineImagesChanged)
    Q_PROPERTY(QString monoFontFamily READ monoFontFamily NOTIFY monoFontFamilyChanged)
    Q_PROPERTY(QString sessionTitle READ sessionTitle NOTIFY sessionChanged)
    Q_PROPERTY(QString sessionStatus READ sessionStatus NOTIFY sessionChanged)
    // The running line: "Working · <latest reasoning heading>" while one is known (#385).
    Q_PROPERTY(QString runStatus READ runStatus NOTIFY sessionChanged)
    Q_PROPERTY(bool sessionRunning READ sessionRunning NOTIFY sessionChanged)
    Q_PROPERTY(bool browserOffered READ browserOffered NOTIFY browserOfferedChanged)
    Q_PROPERTY(QString chromePageId READ chromePageId NOTIFY chromePageIdChanged)
    // ADR 0106: the running turn's latest work report; empty until the turn reports.
    Q_PROPERTY(QVariantMap turnWorkReport READ turnWorkReport NOTIFY turnWorkReportChanged)
    Q_PROPERTY(int atlasRunningCount READ atlasRunningCount NOTIFY atlasRunningCountChanged)
    Q_PROPERTY(bool openPullRequests READ hasOpenPullRequests NOTIFY openPullRequestsChanged)
    Q_PROPERTY(bool agentAvailable READ agentAvailable NOTIFY agentAvailableChanged)
    // ADR 0144: the Linux machine the conversations run on; empty on This Mac.
    Q_PROPERTY(QString hostName READ hostName NOTIFY agentAvailableChanged)
    Q_PROPERTY(bool restoring READ restoring NOTIFY restoringChanged)
    Q_PROPERTY(bool motionEnabled READ motionEnabled CONSTANT)
    Q_PROPERTY(bool workingMotionEnabled READ workingMotionEnabled CONSTANT)
    Q_PROPERTY(QVariantMap presentationState READ presentationState NOTIFY presentationStateChanged)
    Q_PROPERTY(
        QString conversationModel READ conversationModel NOTIFY conversationConfigurationChanged)
    Q_PROPERTY(
        QString conversationEffort READ conversationEffort NOTIFY conversationConfigurationChanged)
    Q_PROPERTY(QString conversationPermission READ conversationPermission NOTIFY
                   conversationConfigurationChanged)
    // The provider an already started conversation is bound to; empty for a new one.
    Q_PROPERTY(QString conversationProvider READ conversationProvider NOTIFY
                   conversationConfigurationChanged)
    // Desktop schedule clock. Null until the shell attaches ComposerSchedule.
    Q_PROPERTY(QObject* scheduleBridge READ scheduleBridge WRITE setScheduleBridge NOTIFY
                   scheduleBridgeChanged)

    Q_PROPERTY(qint64 conversationConfigurationRevision READ conversationConfigurationRevision
                   NOTIFY conversationConfigurationChanged)
    Q_PROPERTY(QVariant conversationCompactWindow READ conversationCompactWindow NOTIFY
                   conversationConfigurationChanged)
    Q_PROPERTY(bool compactWindowSupported READ compactWindowSupported NOTIFY
                   conversationConfigurationChanged)
    Q_PROPERTY(QString compactCommandProvider READ compactCommandProvider NOTIFY
                   conversationConfigurationChanged)
    Q_PROPERTY(bool configurationWritable READ configurationWritable NOTIFY
                   conversationConfigurationChanged)
    Q_PROPERTY(bool modelConfigurationApplying READ modelConfigurationApplying NOTIFY
                   modelConfigurationStateChanged)
    Q_PROPERTY(QString modelConfigurationError READ modelConfigurationError NOTIFY
                   modelConfigurationStateChanged)

    Q_PROPERTY(QVariantMap unsentTurn READ unsentTurn NOTIFY unsentTurnChanged)
    Q_PROPERTY(QString composerScope READ composerScope NOTIFY composerScopeChanged)
    Q_PROPERTY(bool steeringPending READ steeringPending NOTIFY steeringPendingChanged)
    Q_PROPERTY(QVariantList permissions READ permissions CONSTANT)
    Q_PROPERTY(QVariantList models READ models NOTIFY modelsChanged)
    Q_PROPERTY(QVariantMap weeklyLimit READ weeklyLimit NOTIFY weeklyLimitChanged)
    Q_PROPERTY(QVariantMap providerRuntime READ providerRuntime NOTIFY providerRuntimeChanged)
    // Every provider the model picker lists, in order: {id, label ("OpenAI – Codex"), name}.
    Q_PROPERTY(QVariantList providerChoices READ providerChoices CONSTANT)
    Q_PROPERTY(QVariantMap retiredProviders READ retiredProviders CONSTANT)
    // `provider` scopes the snapshot; `context` is conversation-scoped and `limits`
    // contains account-scoped windows.
    Q_PROPERTY(
        QVariantMap claudeAccountUsage READ claudeAccountUsage NOTIFY claudeAccountUsageChanged)
    Q_PROPERTY(QVariantMap usageSnapshot READ usageSnapshot NOTIFY usageSnapshotChanged)
    Q_PROPERTY(QVariantList backgroundTasks READ backgroundTasks NOTIFY backgroundTasksChanged)
    // The open output pane: {taskId, loading, output, totalBytes, truncated, error}.
    Q_PROPERTY(QVariantMap backgroundTaskOutput READ backgroundTaskOutput NOTIFY
                   backgroundTaskOutputChanged)
    Q_PROPERTY(QString statusProvider READ statusProvider NOTIFY conversationsChanged)
    Q_PROPERTY(QVariantList skills READ skills NOTIFY skillsChanged)
    Q_PROPERTY(int fileMentionRevision READ fileMentionRevision NOTIFY fileMentionsChanged)
    Q_PROPERTY(QVariantList attachments READ attachments NOTIFY attachmentsChanged)
    // The shown conversation's message whose images are on their way to a remote host, or why it
    // was not sent (AgentSessionManager::imageSendChanged); empty otherwise.
    Q_PROPERTY(QVariantMap imageSend READ imageSend NOTIFY imageSendChanged)
    Q_PROPERTY(bool compactMode READ compactMode WRITE setCompactMode NOTIFY compactModeChanged)
    // What the empty composer asks for in place of its own wording, for example the Atlas
    // builder's "Ask for a change to <flow>…". Empty keeps the composer's wording.
    Q_PROPERTY(
        QString composerHint READ composerHint WRITE setComposerHint NOTIFY composerHintChanged)
    // The details pane is open; the header's openers then switch its tab.
    Q_PROPERTY(bool detailsOpen READ detailsOpen NOTIFY detailsOpenChanged)
    Q_PROPERTY(
        bool compactWindow READ compactWindow WRITE setCompactWindow NOTIFY compactWindowChanged)
    // The window's stand-in for a title bar, from the desktop shell: `leading` (the header sits
    // at the window's top left, under the window buttons), `buttonsRight` (where they end, 0
    // with a title bar), `toggle` (the header shows the sidebar toggle there), `sidebarOpen`
    // and `movable` (dragging the header moves the window). Empty elsewhere.
    Q_PROPERTY(QVariantMap titleBand READ titleBand WRITE setTitleBand NOTIFY titleBandChanged)
    // How the desktop shell lays out the conversation: "chat", "editor" or "git" (the mock's
    // Git | Editor | Chat switch). The header shows the switch while the shell offers the views
    // (`conversationViewsEnabled`); a view other than Chat shows the header in the shell's header
    // bar (createHeaderBar) instead of above the transcript.
    Q_PROPERTY(QString conversationView READ conversationView NOTIFY conversationViewChanged)
    Q_PROPERTY(
        bool conversationViewsEnabled READ conversationViewsEnabled NOTIFY conversationViewChanged)
    Q_PROPERTY(bool productSidebarVisible READ productSidebarVisible WRITE setProductSidebarVisible
                   NOTIFY productSidebarVisibleChanged)
    // Unscaled pixels; 0 lets the conversation fill the pane.
    Q_PROPERTY(int conversationWidth READ conversationWidth WRITE setConversationWidth NOTIFY
                   conversationWidthChanged)
    // faifocode#598: only the transcript is shown (a conversation on another machine).
    Q_PROPERTY(bool transcriptOnly READ transcriptOnly NOTIFY transcriptOnlyChanged)
  public:
    static constexpr int defaultConversationWidth = 760;

    AgentMessageModel* messageModel() const { return activeMessageModel_; }
    QVariantMap historyState() const { return historyState_; }
    void setHistoryState(const QVariantMap& state) {
        historyState_ = state;
        emit historyStateChanged();
        emit presentationStateChanged();
    }
    void prependMessages(const QVariantList& messages);
    void replaceMessageWindow(const QVariantList& messages);
    // Geometry hints (0 = unknown) size continuation pages to about three viewports.
    // requestToken is echoed back as historyState.requestToken when the request completes.
    Q_INVOKABLE void loadOlderMessages(double viewportHeight = 0, double averageRowHeight = 0,
                                       double requestToken = 0) {
        emit olderMessagesRequested(viewportHeight, averageRowHeight, qint64(requestToken));
    }
    Q_INVOKABLE void loadNewerMessages(double viewportHeight = 0, double averageRowHeight = 0,
                                       double requestToken = 0) {
        emit newerMessagesRequested(viewportHeight, averageRowHeight, qint64(requestToken));
    }
    Q_INVOKABLE void loadLatestMessages() { emit latestMessagesRequested(); }
    Q_INVOKABLE void reportTranscriptExtent(double renderedHeight, double viewportHeight) {
        emit transcriptExtentReported(renderedHeight, viewportHeight);
    }
    Q_INVOKABLE void setTranscriptInputActive(bool active) {
        emit transcriptInputActiveChanged(active);
    }
    Q_INVOKABLE void setTranscriptScrolling(bool scrolling, const QString& readingKey = {}) {
        emit transcriptScrollingChanged(scrolling, readingKey);
    }
    Q_INVOKABLE void setTranscriptReadingKey(const QString& readingKey) {
        emit transcriptReadingKeyChanged(readingKey);
    }
    Q_INVOKABLE void scheduleTranscriptRestore();
    Q_INVOKABLE void copyConversation(const QString& loadedText) {
        if (historyState_.isEmpty())
            copyText(loadedText);
        else
            emit conversationCopyRequested();
    }
    Q_INVOKABLE void cancelConversationCopy() { emit conversationCopyCanceled(); }
    int mermaidRevision() const { return mermaidRevision_; }
    int pathStateRevision() const { return pathStateRevision_; }
    // Assistant Markdown as the transcript shows it: raw HTML escaped. A Mermaid fence stays an
    // ordinary source block until the reader switches that block to its diagram
    // (setMermaidMode); only then is it rendered and shown as an image.
    Q_INVOKABLE QString renderChatMarkdown(const QString& source, const QString& messageKey = {});
    Q_INVOKABLE void setMermaidMode(const QString& messageKey, int ordinal, bool rendered);
    Q_INVOKABLE bool mermaidRendered(const QString& messageKey, int ordinal) const;
    // Where each Mermaid block of a rendered message sits, source or diagram, so the transcript
    // can frame it and offer the switch; and which source fence each code frame belongs to.
    Q_INVOKABLE QVariantMap mermaidLayout(QObject* document, const QString& messageKey) const;
    // The image viewer's item for a rendered diagram, as the mock opens one: { source, caption },
    // or empty for any other image. The viewer scales its image, so the source is a raster large
    // enough to stay sharp at twice the screen; it is the dark rendering once there is one.
    Q_INVOKABLE QVariantMap mermaidViewerImage(const QUrl& url);
    Q_INVOKABLE void installMermaid();
    bool mermaidInstalling() const;
    QString mermaidInstallError() const { return mermaidInstallError_; }
    Q_INVOKABLE QVariantList mermaidPlaceholderPositions(QObject* document) const;
    bool layoutTraceEnabled() const;
    Q_INVOKABLE void traceLayout(const QString& event, const QVariantMap& values);
    QVariantMap unsentTurn() const { return unsentTurn_; }
    void setUnsentTurn(const QVariantMap& turn) {
        if (unsentTurn_ == turn)
            return;
        unsentTurn_ = turn;
        emit unsentTurnChanged();
    }
    Q_INVOKABLE void actOnUnsentTurn(const QString& id, bool retry) {
        emit unsentTurnActionRequested(id, retry);
    }
    QString composerScope() const { return composerScope_; }
    bool steeringPending() const { return steeringPending_; }
    Q_INVOKABLE void steerPrompt(const QString& prompt);
    Q_INVOKABLE void updateConversationConfiguration(const QString& model, const QString& effort,
                                                     const QString& permission,
                                                     const QString& provider = {});
    Q_INVOKABLE void applyModelConfiguration(const QString& model, const QString& effort,
                                             const QString& provider, const QVariantMap& changes);
    void finishModelConfiguration(const QString& error);
    qint64 conversationConfigurationRevision() const { return conversationConfigurationRevision_; }
    QVariant conversationCompactWindow() const { return conversationCompactWindow_; }
    bool compactWindowSupported() const { return compactWindowSupported_; }
    QString compactCommandProvider() const { return compactCommandProvider_; }
    bool configurationWritable() const { return configurationWritable_; }
    bool modelConfigurationApplying() const { return modelConfigurationApplying_; }
    QString modelConfigurationError() const { return modelConfigurationError_; }
    void finishSteering(const QString& path, const QString& conversationId, const QString& prompt,
                        bool accepted);
    QVariantMap imageSend() const { return imageSends_.value(composerScope_); }
    void setImageSendState(const QString& path, const QString& conversationId,
                           const QVariantMap& state);
    void acceptImageSend(const QString& path, const QString& conversationId,
                         const QVariantList& attachments);
    QVariantList permissions() const;
    QVariantList models() const { return models_; }
    QVariantList skills() const { return skills_; }
    QVariantList attachments() const { return attachments_; }
    void setModels(const QVariantList& models) {
        models_ = models;
        emit modelsChanged();
    }
    void setExecutionBranch(const QString& branch, const QString& path = {}, qint64 revision = 1) {
        const QString previousPath = executionPath();
        executionBranch_ = branch;
        executionPath_ = path;
        if (executionPath() != previousPath)
            executionCheckoutChanged();
        if (!path.isEmpty())
            executionContextSwitched_ = revision > 1;
        machineCheckoutChanged();
        emit executionBranchChanged();
        emit presentationStateChanged();
    }
    // ADR 0144: another machine names the checkout in a reply that may fail or never come.
    // Images given by a path wait while it is pending and say why once it is unavailable.
    [[nodiscard]] bool executionCheckoutKnown() const { return !executionPath_.isEmpty(); }
    void setExecutionCheckoutPending() { setMachineCheckoutUnavailable(false); }
    void setExecutionCheckoutUnavailable() { setMachineCheckoutUnavailable(true); }
    // For a transcript whose route does not name the worktree: the agent has moved to another
    // one, so a relative path in the history has no verified source.
    void setExecutionContextSwitched(bool switched);
    [[nodiscard]] bool folderPresent(const QString& path) const;
    [[nodiscard]] bool executionFolderPresent() const;
    QString executionPath() const {
        return executionPath_.isEmpty() ? activePath() : executionPath_;
    }
    Q_INVOKABLE void requestExecutionWorktree() { emit executionWorktreeRequested(); }
    Q_INVOKABLE void requestWorktreeSetup(const QString& taskId) {
        emit worktreeSetupRequested(taskId);
    }
    Q_INVOKABLE void requestConversationWorktree(const QString& id) {
        if (!id.isEmpty())
            emit conversationWorktreeRequested(id);
    }
    Q_INVOKABLE void requestModels() { emit modelsRequested(); }
    QVariantMap weeklyLimit() const { return weeklyLimit_; }
    using UsageReply = std::function<void(const QJsonObject&, const QString&)>;
    using UsageRequester = std::function<void(UsageReply)>;
    void setClaudeUsageRequester(UsageRequester requester) {
        claudeUsageRequester_ = std::move(requester);
    }
    QVariantMap claudeAccountUsage() const { return claudeAccountUsage_; }
    Q_INVOKABLE void requestClaudeAccountUsage();
    QVariantMap usageSnapshot() const { return usageSnapshot_; }
    QString statusProvider() const;
    void setWeeklyLimit(const QVariantMap& value) {
        weeklyLimit_ = value;
        emit weeklyLimitChanged();
    }
    QVariantMap providerRuntime() const { return providerRuntime_; }
    // Each retired provider with what its stored conversations say above the composer.
    static QVariantMap retiredProviders() {
        QVariantMap notices;
        for (const QString& id : retired_providers::list())
            notices.insert(id, retired_providers::message(id, true));
        return notices;
    }
    static QVariantList providerChoices() {
        QVariantList choices;
        for (const auto& entry : provider_display::offered()) {
            const QString id = QString::fromLatin1(entry.id);
            choices.append(QVariantMap{{QStringLiteral("id"), id},
                                       {QStringLiteral("label"), provider_display::choice(id)},
                                       {QStringLiteral("name"), provider_display::name(id)}});
        }
        return choices;
    }
    // ADR 0110: the setup guide for a turn the provider ended with a coded error.
    using TurnGuide = std::function<QVariantMap(const QString& provider, const QString& code,
                                                const QString& message, const QString& model)>;
    void setTurnGuide(TurnGuide guide) { turnGuide_ = std::move(guide); }
    Q_INVOKABLE QVariantMap providerTurnGuide(const QString& provider, const QString& code,
                                              const QString& message,
                                              const QString& model = {}) const {
        return turnGuide_ ? turnGuide_(provider, code, message, model) : QVariantMap{};
    }
    // Check again on a setup guide: the daemon forgets reported failures and probes again.
    Q_INVOKABLE void recheckProviders() { emit providerRecheckRequested(); }
    // A setup command typed into a terminal for the user to run with Return; never run.
    Q_INVOKABLE void typeInTerminal(const QString& command) {
        emit typeInTerminalRequested(command);
    }
    // The self-install card: the same typing, remembered so the card can wait for the install.
    Q_INVOKABLE void typeInstallCommand(const QString& provider, const QString& command) {
        emit installCommandTyped(provider, command);
        emit typeInTerminalRequested(command);
    }
    Q_INVOKABLE void checkInstall(const QString& provider) { emit installCheckRequested(provider); }
    Q_INVOKABLE void dismissInstall(const QString& provider) {
        emit installDismissRequested(provider);
    }
    Q_INVOKABLE QVariantList installAgents() const;
    void setProviderRuntime(const QVariantMap& value) {
        providerRuntime_ = value;
        emit providerRuntimeChanged();
    }
    void setUsageSnapshot(const QVariantMap& value) {
        usageSnapshot_ = value;
        emit usageSnapshotChanged();
    }
    QVariantList backgroundTasks() const { return backgroundTasks_; }
    void setBackgroundTasks(const QVariantList& value) {
        if (backgroundTasks_ == value)
            return;
        backgroundTasks_ = value;
        emit backgroundTasksChanged();
        const QString open = backgroundTaskOutput_.value(QStringLiteral("taskId")).toString();
        if (!open.isEmpty() &&
            std::none_of(value.cbegin(), value.cend(), [&open](const QVariant& task) {
                return task.toMap().value(QStringLiteral("task_id")).toString() == open;
            }))
            closeBackgroundTaskOutput();
    }
    QVariantMap backgroundTaskOutput() const { return backgroundTaskOutput_; }
    Q_PROPERTY(QVariantMap heldMessageStates READ heldMessageStates NOTIFY heldMessageStatesChanged)
    QVariantMap heldMessageStates() const { return heldMessageStates_; }
    using AtlasResultInspector = std::function<QVariantMap(const QString&, const QString&)>;
    void setAtlasResultInspector(AtlasResultInspector inspector) {
        atlasResultInspector_ = std::move(inspector);
    }
    Q_INVOKABLE QVariantMap inspectAtlasResult(const QString& link) const;
    Q_INVOKABLE void openAtlasResult(const QString& link, bool inBrowser);
    Q_INVOKABLE void requestHeldMessageState(const QString& messageId);
    Q_INVOKABLE void releaseHeldMessage(const QString& messageId);
    void acceptHeldMessageState(const QString& messageId, const QVariantMap& value);
    Q_PROPERTY(
        QVariantMap backgroundTaskState READ backgroundTaskState NOTIFY backgroundTaskStateChanged)
    Q_PROPERTY(QVariantMap backgroundTaskActions READ backgroundTaskActions NOTIFY
                   backgroundTaskOutputChanged)
    QVariantMap backgroundTaskState() const { return backgroundTaskState_; }
    QVariantMap backgroundTaskActions() const { return backgroundTaskActions_; }
    void setBackgroundTaskState(const QVariantMap& value);
    Q_INVOKABLE void loadBackgroundTasks(bool more = false) { emit backgroundTasksRequested(more); }
    Q_INVOKABLE void stopBackgroundTask(const QString& taskId);
    Q_INVOKABLE void requestBackgroundTaskOutput(const QString& taskId);
    Q_INVOKABLE void closeBackgroundTaskOutput() {
        ++backgroundTaskRequest_;
        backgroundTaskOutput_.clear();
        emit backgroundTaskOutputChanged();
    }
    void acceptBackgroundTaskResult(const QString& taskId, const QString& action,
                                    const QVariantMap& result);
    Q_INVOKABLE void requestWeeklyLimit() { emit weeklyLimitRequested(); }
    Q_INVOKABLE void refreshSkills();
    Q_INVOKABLE QVariantList skillSuggestions(const QString& query) const;
    Q_INVOKABLE void toggleSkill(const QString& path, bool enabled);
    // Files and folders of the conversation worktree matching an `@` mention query. Never
    // blocks: the worktree is listed off the GUI thread, and fileMentionRevision changes when
    // a listing lands, so a binding that reads it asks again.
    Q_INVOKABLE QVariantList fileMentionSuggestions(const QString& query);
    // ADR 0027: `#` completes conversation numbers from the directory below.
    // `prefix` is how the user started the mention, "#" or "@agent/"; suggestions insert it.
    Q_INVOKABLE QVariantList conversationMentionSuggestions(
        const QString& query, const QString& prefix = QStringLiteral("#")) const;
    Q_INVOKABLE void refreshFileMentions();
    int fileMentionRevision() const { return fileMentionRevision_; }
    Q_INVOKABLE void chooseAttachments();
    Q_INVOKABLE bool pasteClipboardImage();
    Q_INVOKABLE void addAttachments(const QStringList& paths);
    Q_INVOKABLE void removeAttachment(int index);
    // AgentWorkspaceTerminalText.cpp. Adds text of a terminal to the draft of a conversation,
    // beside what is there, and sends nothing. Returns why it could not, or an empty string.
    [[nodiscard]] QString attachTerminalText(const QString& path, const QString& conversationId,
                                             const terminal_attachment::Content& content);
    // Exactly what such an attachment adds to the message.
    Q_INVOKABLE QString terminalAttachmentText(const QString& path) const;
    // The host took the message, or it `failed` and its terminal text goes back to the draft.
    void settleSubmission(const QString& path, const QString& conversationId, bool failed);
    // The conversation is gone, so nobody can send or remove what its draft had attached.
    void dropConversationAttachments(const QString& path, const QString& conversationId);
    Q_INVOKABLE void submitConfiguredPrompt(const QString& prompt, const QVariantMap& options);
    explicit AgentWorkspaceView(QWidget* parent = nullptr);
    ~AgentWorkspaceView() override;

    void setWorktrees(const QVector<GitWorktree>& worktrees, const QString& activePath,
                      const QSet<QString>& liveSessionPaths = {},
                      const QSet<QString>& conversationPaths = {});
    void setActivePath(const QString& path);
    // Source Control's uncommitted files in `root`, relative to it, for the changed-files
    // card's "Not committed" note.
    void setWorkingChanges(const QString& root, const QStringList& relativePaths);
    int workingChangesRevision() const { return workingChangesRevision_; }
    // Whether any of `paths` (relative to the conversation's checkout, or absolute) has
    // uncommitted changes there; false while Source Control shows another checkout.
    Q_INVOKABLE bool hasUncommittedChange(const QStringList& paths) const;
    QString repositoryName() const { return repositoryName_; }
    void setRepositoryName(const QString& name) {
        if (repositoryName_ == name)
            return;
        repositoryName_ = name;
        emit repositoryNameChanged();
    }
    // Refresh renderer colours and editor mono preferences. Interface zoom is owned
    // by faifo::Appearance; the legacy size argument is retained for shell callers.
    void applyTheme(const ThemePalette& palette, int interfaceFontSizePixels = 14);
    void applyColorScheme(const ColorScheme& scheme, int interfaceFontSizePixels = 14);
    void focusPrompt();
    void setAgentAvailable(bool available);
    void setHostName(const QString& name) {
        hostName_ = name;
        rebuildSkillModel();
        rebuildWorktreeModel();
        emit agentAvailableChanged();
        emit presentationStateChanged();
        emit messageBaseUrlChanged();
    }
    [[nodiscard]] QString hostName() const { return hostName_; }
    void setRestoring(bool restoring);
    void setCompactMode(bool compact);
    void setProductSidebarVisible(bool visible);
    // faifocode#598: shows only the transcript, without the sidebar, header, composer or local
    // panes, for a conversation that lives on another machine. Actions that need this Mac's
    // files or panes (open, diff, reveal, report, team task) report `localActionReason`
    // through composerErrorOccurred() instead of acting on a local path.
    void setTranscriptOnly(const QString& localActionReason);
    [[nodiscard]] bool transcriptOnly() const { return !localActionReason_.isEmpty(); }
    void setCompactWindow(bool compact);
    [[nodiscard]] bool compactWindow() const { return compactWindow_; }
    [[nodiscard]] bool detailsOpen() const { return detailsOpen_; }
    void setDetailsOpen(bool open) {
        if (open == detailsOpen_)
            return;
        detailsOpen_ = open;
        emit detailsOpenChanged();
    }
    Q_INVOKABLE void requestCompactWindow() { emit compactWindowRequested(); }
    [[nodiscard]] QVariantMap titleBand() const { return titleBand_; }
    void setTitleBand(const QVariantMap& band) {
        if (band == titleBand_)
            return;
        titleBand_ = band;
        emit titleBandChanged();
    }
    // "toggle-sidebar", "move" (from a press in the header) or "double-click".
    Q_INVOKABLE void requestTitleBand(const QString& action) { emit titleBandRequested(action); }
    [[nodiscard]] QString conversationView() const { return conversationView_; }
    [[nodiscard]] bool conversationViewsEnabled() const { return conversationViewsEnabled_; }
    void setConversationView(const QString& view, bool enabled);
    // The header's view switch: the shell decides, and answers with setConversationView.
    Q_INVOKABLE void requestConversationView(const QString& view) {
        emit conversationViewRequested(view);
    }
    // The header alone, for a shell that lays other panes beside the conversation and needs the
    // header across all of them (AgentWorkspaceHeaderBar.cpp). It shares this view's QML engine
    // and `agentHost`, so both headers show the same state; its menus and tooltips open as
    // windows of their own, since the bar is only as tall as the header. Created once; the
    // view deletes it before its engine.
    [[nodiscard]] QWidget* createHeaderBar(QWidget* parent);
    void setConversationWidth(int pixels);
    // Keeps another machine's drafts and enabled skills apart (agent_storage). Set before the
    // first folder is opened; empty is this computer.
    void setStorageScope(const QString& scope) { storageScope_ = scope; }
    void setConversations(const QVariantList& conversations);
    void setSessionState(const QString& title, const QString& status, bool running);
    [[nodiscard]] QObject* scheduleBridge() const { return scheduleBridge_; }
    void setScheduleBridge(QObject* bridge) {
        if (bridge == scheduleBridge_)
            return;
        scheduleBridge_ = bridge;
        emit scheduleBridgeChanged();
    }
    void setConversationConfiguration(const QVariantMap& configuration);
    void resetMessages(const QVariantList& messages, const QString& conversationScope = {});
    void appendMessage(const QVariantMap& message);
    void updateMessage(int index, const QVariantMap& message);

    [[nodiscard]] QVariantList worktrees() const;
    [[nodiscard]] QVariantList conversations() const;
    [[nodiscard]] QObject* conversationList() const;
    [[nodiscard]] QString activePath() const;
    [[nodiscard]] QString monoFontFamily() const;
    [[nodiscard]] QString sessionTitle() const;
    [[nodiscard]] QString sessionStatus() const;
    [[nodiscard]] QString runStatus() const {
        return agent_message::workingLine(sessionStatus_, workingDetail_);
    }
    void setWorkingDetail(const QString& detail) {
        if (workingDetail_ == detail)
            return;
        workingDetail_ = detail;
        emit sessionChanged();
    }
    [[nodiscard]] bool sessionRunning() const noexcept;
    [[nodiscard]] int atlasRunningCount() const noexcept { return atlasRunningCount_; }
    [[nodiscard]] bool hasOpenPullRequests() const noexcept { return hasOpenPullRequests_; }
    void setHasOpenPullRequests(bool open) {
        if (hasOpenPullRequests_ == open)
            return;
        hasOpenPullRequests_ = open;
        emit openPullRequestsChanged();
    }
    void setAtlasRunningCount(int count) {
        count = std::max(0, count);
        if (atlasRunningCount_ == count)
            return;
        atlasRunningCount_ = count;
        emit atlasRunningCountChanged();
    }
    [[nodiscard]] bool agentAvailable() const noexcept;
    [[nodiscard]] bool restoring() const noexcept { return restoring_; }
    [[nodiscard]] bool motionEnabled() const noexcept { return motionEnabled_; }
    [[nodiscard]] bool workingMotionEnabled() const noexcept { return workingMotionEnabled_; }
    [[nodiscard]] QVariantMap presentationState() const;
    [[nodiscard]] bool compactMode() const noexcept { return compactMode_; }
    [[nodiscard]] QString composerHint() const { return composerHint_; }
    void setComposerHint(const QString& hint) {
        if (composerHint_ == hint)
            return;
        composerHint_ = hint;
        emit composerHintChanged();
    }
    [[nodiscard]] bool productSidebarVisible() const noexcept { return productSidebarVisible_; }
    [[nodiscard]] int conversationWidth() const noexcept { return conversationWidth_; }
    [[nodiscard]] QString conversationModel() const;
    [[nodiscard]] QString conversationEffort() const;
    [[nodiscard]] QString conversationProvider() const;
    [[nodiscard]] QString conversationPermission() const;
    [[nodiscard]] QQuickView* quickView() const;
    // True when `position` (window coordinates) is on a conversation header but on none of its
    // controls.
    [[nodiscard]] bool headerDragAreaAt(const QPoint& position) const;

    void prepareBenchmarkMessages(int count);
    void setBenchmarkScrollProgress(double progress);
    [[nodiscard]] int benchmarkMessageCount() const;
    [[nodiscard]] int benchmarkWarmTranscriptCount() const;
    [[nodiscard]] bool benchmarkUsableViewport() const;
    [[nodiscard]] bool benchmarkMaterializing() const {
        return activeMessageModel_->materializing();
    }

    Q_INVOKABLE void selectWorktree(const QString& path);
    Q_INVOKABLE void openRelativeFile(const QString& path);
    Q_INVOKABLE void openTranscriptFileLink(const QString& path, qint64 cursor);
    Q_INVOKABLE void openActivityFileLink(const QString& path, qint64 cursor);
    Q_INVOKABLE void requestTerminal();
    Q_INVOKABLE void requestPullRequests() {
        if (!localActionRefused())
            emit pullRequestsRequested();
    }
    // ADR 0106: opens the details pane's Report tab for the active conversation.
    Q_INVOKABLE void requestWorkReport() {
        if (!localActionRefused())
            emit workReportRequested();
    }
    [[nodiscard]] QVariantMap turnWorkReport() const { return turnWorkReport_; }
    // Set while the active conversation's turn runs; a new turn or conversation clears it.
    void setTurnWorkReport(const QVariantMap& report) {
        if (report == turnWorkReport_)
            return;
        turnWorkReport_ = report;
        emit turnWorkReportChanged();
    }
    // The transcript's browser row offers Show Browser while the agent's page is not in view.
    [[nodiscard]] bool browserOffered() const noexcept { return browserOffered_; }
    void setBrowserOffered(const bool offered) {
        if (offered == browserOffered_)
            return;
        browserOffered_ = offered;
        emit browserOfferedChanged();
    }
    Q_INVOKABLE void requestShowBrowser() { emit showBrowserRequested(); }
    [[nodiscard]] QString chromePageId() const { return chromePageId_; }
    void setChromePageId(const QString& pageId) {
        if (pageId == chromePageId_)
            return;
        chromePageId_ = pageId;
        emit chromePageIdChanged();
    }
    Q_INVOKABLE void requestShowChrome(const QString& pageId) { emit showChromeRequested(pageId); }
    // The header's Changes: the details pane's Changes tab for the active worktree.
    Q_INVOKABLE void requestChanges() { emit changesRequested(); }
    // ADR 2026-12-29: the handover the shown team leader started a round with, read by
    // teamHandoverRequested and answered through teamHandoverRead.
    Q_INVOKABLE void readTeamHandover(int round);
    // A section such as "storage" opens on it; none opens Settings where it was.
    Q_INVOKABLE void requestSettings(const QString& section = {}) {
        emit settingsRequested(section);
    }
    // ADR 0114 (#467): each member conversation's role, by daemon session id, as
    // {team_id, team_name, role, label, color}. The header locks the worktree scope.
    Q_PROPERTY(QVariantMap teamRoles READ teamRoles NOTIFY teamRolesChanged)
    QVariantMap teamRoles() const { return teamRoles_; }
    void setTeamRoles(const QVariantMap& roles) {
        if (teamRoles_ != roles) {
            teamRoles_ = roles;
            emit teamRolesChanged();
        }
    }
    // #468: a team block's Open T-n. The task is of the open conversation's team, or else of
    // the member team named in the block.
    Q_INVOKABLE void requestTeamTask(const QString& teamName, const QString& taskId);
    Q_INVOKABLE void requestOwnerPlanning(const QString& action, const QString& teamId,
                                          const QString& roundId, qint64 revision,
                                          const QString& taskId);
    // The gathering notice's Settings: how long this team's updates are held.
    Q_INVOKABLE void requestLeaderUpdates(const QString& teamId);
    Q_INVOKABLE void requestProductNavigation(const QString& destination) {
        if (!destination.isEmpty() && !localActionRefused())
            emit productNavigationRequested(destination);
    }
    Q_INVOKABLE void requestAddWorktree();
    Q_INVOKABLE void requestWorktreeContextMenu(const QString& path) {
        emit worktreeContextMenuRequested(path);
    }
    Q_INVOKABLE void requestNewSession();
    Q_INVOKABLE void requestClearSession();
    Q_INVOKABLE void requestCurrentFileDiff();
    // `cursor`: the completed event that changed the file. After the conversation moved to
    // another checkout, a relative path opens from the one that event ran in.
    Q_INVOKABLE void requestFileDiff(const QString& path, qint64 cursor = 0);
    Q_INVOKABLE QString absoluteFilePath(const QString& path) const;
    Q_INVOKABLE QString displayFilePath(const QString& path) const;
    Q_INVOKABLE QString revealFileActionText() const;
    Q_INVOKABLE QString revealableFilePath(const QString& path) const;
    Q_INVOKABLE void revealFile(const QString& path);
    // True once a background check found no file or directory at `path`. Never blocks: an
    // unchecked or stale path is queued for a batched off-thread check and reads as present
    // until that check lands; pathStateRevision changes only when an answer flips.
    Q_INVOKABLE bool pathMissing(const QString& path);
    Q_INVOKABLE void copyText(const QString& text);
    // The image viewer's host tools (AgentWorkspaceImages.cpp). `source` is a viewer item's
    // URL and `rotation` the viewer's turn in degrees.
    // ADR 0144: the transcript belongs to another machine, so none of its paths is looked up on
    // this computer.
    [[nodiscard]] bool onOtherMachine() const;
    // Reads session.media.read for the shown conversation (AgentWorkspaceMachineImages.cpp).
    void setMachineImageReader(
        std::function<
            void(const QJsonObject& request,
                 const std::function<void(const QJsonObject& reply, const QString& error)>&)>
            reader);
    // The machine answers again after a lost connection.
    void retryMachineImages();
    [[nodiscard]] int machineImageRevision() const { return machineImageRevision_; }
    // {source, reason, loading} for an image a row names on the other machine.
    Q_INVOKABLE QVariantMap machineImage(const QString& source);
    // What the viewer opens for a row's image; empty while the machine has not sent it.
    Q_INVOKABLE QUrl shownImage(const QUrl& source);
    Q_INVOKABLE QString imageCaption(const QUrl& source) const;
    Q_INVOKABLE bool copyImage(const QUrl& source, int rotation);
    // The saved path, or empty when the image could not be written.
    Q_INVOKABLE QString saveImageToDownloads(const QUrl& source);
    Q_INVOKABLE bool printImage(const QUrl& source, int rotation, const QString& title);
    // The viewer's Fullscreen tool turns the top-level window, not the embedded Quick one.
    Q_INVOKABLE void toggleWindowFullScreen();
    // The top-level window's area in screen coordinates. The workspace is a Quick window
    // inside it, so the image viewer opens its own window over this area to cover all of it.
    Q_INVOKABLE QRect hostWindowGeometry() const;
    Q_INVOKABLE void copySelectedText(QString text);
    Q_INVOKABLE QString composerDraft(const QString& scope) const;
    Q_INVOKABLE void saveComposerDraft(const QString& scope, const QString& text) const;
    // The reserved Mermaid box, so the overlay that draws it and the document
    // that reserves it cannot disagree about its size.
    Q_INVOKABLE qreal mermaidFrameHeight(qreal availableWidth) const;
    Q_INVOKABLE void formatComposerDocument(QObject* document, qreal fontPixelSize);
    Q_INVOKABLE void formatMessageDocument(QObject* document, qreal fontPixelSize,
                                           qreal availableWidth);
    Q_INVOKABLE QVariantList messageCodeBlocks(QObject* document) const;
    // Colours the shell command in an activity's command or details text.
    Q_INVOKABLE void formatCommandDocument(QObject* document, const QString& command);
    QUrl messageBaseUrl() const;
    Q_INVOKABLE QUrl messageImageAt(QObject* document, int position) const;
    Q_INVOKABLE QString messageLinkAt(QObject* document, int position) const;
    // Oriented pixel size from the image header (no decode); invalid if unknown.
    Q_INVOKABLE QSize messageImageSize(const QUrl& source) const;
    Q_INVOKABLE void selectConversation(const QString& conversationId);
    Q_INVOKABLE void requestRenameConversation(const QString& conversationId);
    Q_INVOKABLE void requestArchiveConversation(const QString& conversationId) {
        if (!conversationId.isEmpty())
            emit conversationArchiveRequested(conversationId);
    }
    Q_INVOKABLE void requestDeleteConversation(const QString& conversationId) {
        if (!conversationId.isEmpty())
            emit conversationDeleteRequested(conversationId);
    }
    Q_INVOKABLE void requestForkConversation(const QString& conversationId) {
        if (!conversationId.isEmpty())
            emit conversationForkRequested(conversationId);
    }
    Q_INVOKABLE void stopAgent();
    Q_INVOKABLE void submitPrompt(const QString& prompt);
    Q_INVOKABLE void answerQuestion(const QString& messageKey, const QVariantMap& answers) {
        emit questionAnswered(messageKey, answers);
    }
    Q_INVOKABLE void answerDecision(const QString& messageKey, const QString& choiceId) {
        emit decisionAnswered(messageKey, choiceId);
    }
    Q_INVOKABLE QString resolveTranscriptPayload(const QString& reference) {
        return activeMessageModel_ ? activeMessageModel_->resolvePayload(reference) : QString{};
    }
    Q_INVOKABLE QString transcriptCopyText() const;
    Q_INVOKABLE QString entryCopyText(const QVariantMap& entry) const;
    Q_INVOKABLE QStringList codeBlockSources(const QString& markdown) const;
    // Edit menu routing: delivers the shortcut directly to the focused Quick item.
    void sendEditShortcut(QKeySequence::StandardKey key);
    // Edit > Find routing: open the transcript find bar, or step to the next/previous match.
    void openTranscriptFind();
    void findInTranscript(bool backwards);
    // Set by hosts whose own Find/Find Next/Find Previous actions route to the transcript; the
    // workspace then registers no competing shortcuts for those sequences.
    [[nodiscard]] bool findActionsProvided() const noexcept { return findActionsProvided_; }
    void setFindActionsProvided(bool provided);
    // Whether keyboard focus is inside this workspace, its Quick scene included.
    [[nodiscard]] bool hasFocusWithin() const;
    using TranscriptPayloadSource =
        std::function<QVariant(const QString&, const QString&, const QString&)>;
    void setTranscriptPayloadSource(TranscriptPayloadSource source);
    // Numbered conversations on this computer ({number, title, provider, running, path}).
    using ConversationDirectory = std::function<QVariantList()>;
    void setConversationDirectory(ConversationDirectory directory) {
        conversationDirectory_ = std::move(directory);
    }

  signals:
    void scheduleBridgeChanged();
    void teamRolesChanged();
    void teamHandoverRequested(const QString& teamId, int round);
    void teamHandoverRead(int round, const QString& text);
    void teamTaskRequested(const QString& teamId, const QString& taskId);
    void ownerPlanningRequested(const QString& action, const QString& teamId,
                                const QString& roundId, qint64 revision, const QString& taskId);
    void leaderUpdatesRequested(const QString& teamId);
    void activityGroupRequested(const QString& scope, const QString& key, bool expanded);
    void historyStateChanged();
    void findActionsProvidedChanged();
    void transcriptInputActiveChanged(bool active);
    void transcriptScrollingChanged(bool scrolling, const QString& readingKey);
    void transcriptReadingKeyChanged(const QString& readingKey);
    void transcriptExtentReported(double renderedHeight, double viewportHeight);
    void olderMessagesRequested(double viewportHeight, double averageRowHeight,
                                qint64 requestToken);
    void newerMessagesRequested(double viewportHeight, double averageRowHeight,
                                qint64 requestToken);
    void latestMessagesRequested();
    void conversationCopyRequested();
    void conversationCopyCanceled();
    void mermaidChanged();
    void messageBaseUrlChanged();
    void machineImagesChanged();
    void pathStatesChanged();
    void composerScopeChanged();
    void unsentTurnChanged();
    void unsentTurnActionRequested(const QString& id, bool retry);
    void steeringPendingChanged();
    void steeringPromptSubmitted(const QString& prompt, const QVariantList& attachments,
                                 const QString& displayText);
    void composerErrorOccurred(const QString& message);
    void transcriptOnlyChanged();
    void fileMentionsChanged();
    // The worktree file list that inline-code links resolve against arrived or changed.
    void fileLinksChanged();
    void steeringAccepted(const QString& scope, const QString& prompt);
    void modelsChanged();
    void skillsChanged();
    void executionWorktreeRequested();
    void worktreeSetupRequested(const QString& taskId);
    void conversationWorktreeRequested(const QString& conversationId);
    void executionBranchChanged();
    void modelsRequested();
    void weeklyLimitChanged();
    void providerRuntimeChanged();
    void usageSnapshotChanged();
    void claudeAccountUsageChanged();
    void backgroundTasksChanged();
    void backgroundTaskStateChanged();
    void backgroundTaskOutputChanged();
    void atlasResultsChanged();
    void atlasResultOpenRequested(const QString& path, const QString& root, bool inBrowser);
    void heldMessageStatesChanged();
    void heldMessageActionRequested(const QString& messageId, bool release);
    void backgroundTaskStopRequested(const QString& taskId);
    void backgroundTaskOutputRequested(const QString& taskId, const QString& cursor,
                                       quint64 request);
    void backgroundTasksRequested(bool more);
    void backgroundTaskFailed(const QString& message);
    void weeklyLimitRequested();
    void attachmentsChanged();
    void imageSendChanged();
    void imageSendCancelRequested();
    void configuredPromptSubmitted(const QString& prompt, const QVariantMap& options,
                                   const QVariantList& attachments);
    void worktreesChanged();
    void conversationsChanged();
    void activePathChanged();
    void workingChangesChanged();
    void repositoryNameChanged();
    void repositoryPickerRequested();
    void monoFontFamilyChanged();
    void documentStyleChanged();
    void sessionChanged();
    void browserOfferedChanged();
    void showBrowserRequested();
    void chromePageIdChanged();
    void showChromeRequested(const QString& pageId);
    void agentAvailableChanged();
    void restoringChanged();
    void presentationStateChanged();
    void conversationConfigurationChanged();
    void modelConfigurationStateChanged();
    void modelConfigurationFinished(const QString& error);
    void messageModelChanged();
    void compactModeChanged();
    void composerHintChanged();
    void productSidebarVisibleChanged();
    void compactWindowChanged();
    void detailsOpenChanged();
    void compactWindowRequested();
    void titleBandChanged();
    void titleBandRequested(const QString& action);
    void conversationViewChanged();
    void conversationViewRequested(const QString& view);
    void conversationWidthChanged();
    void conversationConfigurationRequested(const QString& model, const QString& effort,
                                            const QString& permission, const QString& provider,
                                            const QVariantMap& changes);
    void worktreeActivated(const QString& path);
    void fileOpenRequested(const QString& relativePath);
    void recordedFileOpenRequested(const QString& link, qint64 cursor);
    void fileDiffRequested(const QString& relativePath);
    void terminalRequested();
    void workReportRequested();
    void pullRequestsRequested();
    void openPullRequestsChanged();
    void turnWorkReportChanged();
    void changesRequested();
    void settingsRequested(const QString& section);
    void providerRecheckRequested();
    // The newest Check again ended (ProviderRuntimeStatus::checked).
    void providerChecked(bool ok, const QString& error);
    void typeInTerminalRequested(const QString& command);
    void installCommandTyped(const QString& provider, const QString& command);
    void installCheckRequested(const QString& provider);
    void installDismissRequested(const QString& provider);
    void productNavigationRequested(const QString& destination);
    void atlasRunningCountChanged();
    void addWorktreeRequested();
    void worktreeContextMenuRequested(const QString& path);
    void newSessionRequested();
    void clearSessionRequested();
    void currentFileDiffRequested();
    void conversationActivated(const QString& conversationId);
    void conversationRenameRequested(const QString& conversationId);
    void conversationArchiveRequested(const QString& conversationId);
    void conversationDeleteRequested(const QString& conversationId);
    void conversationForkRequested(const QString& conversationId);
    void stopRequested();
    void promptSubmitted(const QString& prompt);
    void questionAnswered(const QString& messageKey, const QVariantMap& answers);
    void decisionAnswered(const QString& messageKey, const QString& choiceId);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    // Emits the transcript-only reason and returns true when local actions are unavailable.
    bool localActionRefused();
    void setupToastAvoidance();
    void refreshToastAncestors();
    void stopToastAvoidance();
    void updateToastAvoidance();

    QString localActionReason_;
    QList<QPointer<QWidget>> toastAncestors_;
    QPointer<QWidget> toastHost_;
    bool toastAvoidanceTeardown_{false};
    QString executionBranch_;
    QString executionPath_;
    bool executionContextSwitched_{false};
    // hasUncommittedChange() reads the execution path, which QML cannot track.
    void executionCheckoutChanged();
    void flushStreamingMessages();
    QTimer* streamUpdateTimer_{nullptr};
    QMap<int, QVariantMap> pendingStreamingMessages_;
    AgentMessageModel* activeMessageModel_{nullptr};
    QHash<QString, AgentMessageModel*> messageModels_;
    TranscriptPayloadSource transcriptPayloadSource_;
    ConversationDirectory conversationDirectory_;
    QVariantMap historyState_;
    QQuickItem* transcriptPolish_{nullptr};
    MermaidRenderer* mermaidRenderer_{nullptr};
    void applyDocumentPalette(const ThemePalette& palette, bool forceSyntax = false);
    ThemePalette mermaidPalette_;
    std::shared_ptr<const ColorScheme> colorScheme_;
    QSet<QString> mermaidImages_;
    QString workingChangesRoot_;
    QSet<QString> workingChanges_;
    int workingChangesRevision_{0};
    // The diagram source behind each rendered image, for the viewer's dark rendering.
    QHash<QString, QString> mermaidDiagrams_;
    // "messageKey#ordinal" of the Mermaid fences the reader switched to their diagram.
    QSet<QString> mermaidRendered_;
    // What each fence of a message turned into the last time it was rendered: kept as source
    // (a code frame) or replaced by one image. Frames and images are matched back to fences by it.
    struct FenceOutcome {
        bool mermaid{false};
        int ordinal{-1};
        bool complete{true};
        bool image{false};
    };
    QHash<QString, QVector<FenceOutcome>> fenceOutcomes_;
    mutable QHash<QString, QSize> messageImageSizes_;
    int mermaidRevision_{0};
    struct PathState {
        bool exists{true};
        qint64 checkedAt{0};
    };
    void checkPendingPaths();
    void applyPathStates(const QHash<QString, bool>& results, qint64 checkedAt);
    QHash<QString, PathState> pathStates_;
    QHash<QString, QString> pendingPathChecks_;
    bool pathCheckRunning_{false};
    int pathStateRevision_{0};
    QProcess* mermaidInstaller_{nullptr};
    bool mermaidInstallOffered_{false};
    QString mermaidInstallOutput_;
    QString mermaidInstallError_;
    void rebuildWorktreeModel();
    void rebuildSkillModel();
    void rebuildSkillModelLater();
    void settleSkillModel();
    void loadEnabledSkills();
    void saveEnabledSkills() const;
    void saveAttachmentDraft(const QString& scope) const;
    void saveAttachmentDraft(const QString& scope, const QVariantList& attachments) const;
    [[nodiscard]] QVariantList loadAttachmentDraft(const QString& scope) const;
    [[nodiscard]] QVariantList skillsForPrompt(const QString& prompt) const;
    // False when a mention points outside the conversation worktree; the error is emitted.
    [[nodiscard]] bool referencedPathsForPrompt(const QString& prompt, QVariantList& paths);
    void setComposerScope(const QString& scope);
    [[nodiscard]] bool imageSendActive() const;
    // Removing an image that is being sent stops the message; removing one that failed clears
    // its error.
    void settleImageSendAfterRemoval(const QString& path);
    // Whether the message being sent carries this attachment, and whether it can no longer be
    // stopped.
    [[nodiscard]] bool imageSendHolds(const QString& path) const;
    [[nodiscard]] bool imageSendSubmitting(const QString& path) const;
    // Takes what a message carried out of that conversation's draft; anything added since stays.
    void dropSentAttachments(const QString& scope, const QVariantList& sent);

    QString composerScope_;
    QString storageScope_;
    QVariantMap unsentTurn_;
    bool steeringPending_{false};
    QString steeringScope_;
    QString steeringPrompt_;
    QString steeringSubmittedPrompt_;
    QVariantList steeringAttachments_;
    QHash<QString, QVariantList> attachmentDrafts_;
    // By composer scope: terminal text of a message the host has not answered yet.
    QHash<QString, QVariantList> submittedTerminalText_;
    [[nodiscard]] QVariantList draftAttachments(const QString& scope) const;
    void setDraftAttachments(const QString& scope, const QVariantList& attachments);
    // By composer scope: a message can still be on its way while another conversation is shown.
    QHash<QString, QVariantMap> imageSends_;
    // The composer text each scope last sent, cleared from its draft once the host accepts it.
    QHash<QString, QString> submittedDrafts_;
    QVariantList models_;
    QVariantMap weeklyLimit_;
    QVariantMap providerRuntime_;
    QVariantMap usageSnapshot_;
    QVariantMap claudeAccountUsage_;
    UsageRequester claudeUsageRequester_;
    TurnGuide turnGuide_;
    QVariantList backgroundTasks_;
    QVariantMap backgroundTaskState_;
    QVariantMap backgroundTaskActions_;
    quint64 backgroundTaskRequest_{0};
    AtlasResultInspector atlasResultInspector_;
    QVariantMap heldMessageStates_;
    QString heldMessageScope_;
    QVariantMap teamRoles_;
    QVariantMap backgroundTaskOutput_;
    QVariantList skills_;
    QSet<QString> enabledSkillPaths_;
    quint64 skillScanGeneration_{0};
    bool skillScanPending_{false};
    QString fileMentionRoot_;
    QStringList fileMentionEntries_;
    QStringList fileMentionFoldedEntries_;
    QElapsedTimer fileMentionAge_;
    QString fileMentionLoadingRoot_;
    int fileMentionRevision_{0};
    QVariantList attachments_;
    QQuickView* view_{nullptr};
    bool sendingEditShortcut_{false};
    QWidget* container_{nullptr};
    QHash<QString, quint64> renderLastUsed_;
    transcript_cache::Registration cacheRegistration_{
        [this](std::vector<transcript_cache::Entry>& entries) {
            collectRenderTranscripts(entries);
        }};
    // Agents delete and recreate worktrees mid-turn; nothing else re-reads the folder, so
    // the missing-worktree notice and status follow the disk on this timer.
    QTimer* folderPresenceTimer_{nullptr};
    TranscriptFileLinks fileLinks_;
    bool folderPresent_{true};
    QString activeRenderScope_;
    QVector<GitWorktree> sourceWorktrees_;
    QSet<QString> liveSessionPaths_;
    QSet<QString> conversationPaths_;
    QVariantList worktrees_;
    QVariantList conversations_;
    ConversationListModel* conversationList_{nullptr};
    QString monoFontFamily_;
    // Bootstrap the HTML/Mermaid renderer even when the first palette is unchanged.
    bool themeApplied_{false};
    QString activePath_;
    QString repositoryName_;
    QObject* scheduleBridge_{nullptr};
    QString sessionTitle_{QStringLiteral("New conversation")};
    QString sessionStatus_{QStringLiteral("Ready")};
    QString workingDetail_;
    bool sessionRunning_{false};
    bool browserOffered_{false};
    QString chromePageId_;
    QVariantMap turnWorkReport_;
    int atlasRunningCount_{0};
    bool hasOpenPullRequests_{false};
    bool findActionsProvided_{false};
    bool agentAvailable_{true};
    // A worktree path as it is compared: resolved on this disk, or only cleaned when it is
    // another machine's.
    [[nodiscard]] QString worktreePath(const QString& path) const;
    [[nodiscard]] MachineImages* machineImages();
    void machineCheckoutChanged();
    void setMachineCheckoutUnavailable(bool unavailable);
    [[nodiscard]] QString machineImageName(const QUrl& source) const;
    [[nodiscard]] bool machineImageFile(const QUrl& file) const;
    [[nodiscard]] QString machineMarkdown(const QString& source);
    MachineImages* machineImages_{nullptr};
    int machineImageRevision_{0};
    bool machineCheckoutKnown_{false};
    bool machineCheckoutUnavailable_{false};
    QString hostName_;
    bool restoring_{false};
    // Keep status indicators static to avoid a continuous Qt Quick render loop.
    bool motionEnabled_{false};
    bool workingMotionEnabled_{!qEnvironmentVariableIsSet("FAIFOCODE_REDUCED_MOTION")};
    bool compactMode_{false};
    QString composerHint_;
    bool productSidebarVisible_{true};
    bool compactWindow_{false};
    QVariantMap titleBand_;
    QString conversationView_{QStringLiteral("chat")};
    bool conversationViewsEnabled_{false};
    QPointer<QWidget> headerBar_;
    QQuickView* headerBarView_{nullptr};
    void destroyHeaderBar();
    bool detailsOpen_{false};
    int conversationWidth_{defaultConversationWidth};
    qint64 conversationConfigurationRevision_{0};
    QVariant conversationCompactWindow_;
    bool compactWindowSupported_{false};
    QString compactCommandProvider_;
    bool configurationWritable_{true};
    bool modelConfigurationApplying_{false};
    QString modelConfigurationError_;
    QString conversationModel_;
    QString conversationEffort_;
    QString conversationProvider_;
    QString conversationPermission_{QStringLiteral("workspace-write")};

    void touchRenderTranscript(const QString& scope);
    void releaseRenderTranscript(const QString& scope);
    void collectRenderTranscripts(std::vector<transcript_cache::Entry>& entries);
};

} // namespace faifocode
