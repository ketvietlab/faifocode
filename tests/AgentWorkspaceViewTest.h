#pragma once

#include "ui/Theme.h"

#include <QObject>
#include <QQuickItem>
#include <QWindow>

class AgentWorkspaceViewTest final : public QObject {
    Q_OBJECT

  private slots:
    void init();
    void markdownTableAfterCodeKeepsHeaderCells();
    void manualCompactWindow();
    void builtInBrowserSkillFollowsBrowserTools();
    void pathChangeScansSkillsOffTheGuiThread();
    void loadsQmlAndMapsWorktrees();
    void leaderChatOffersCurrentOwnerPlanningActions();
    void leaderChatSaysItGathersUpdates();
    void mentionsOnlyFilesInConversationWorktree();
    void sidebarGroupsConversationsWithoutWorktreeRail();
    void restoringDoesNotCoverChatPane();
    void weeklyLimitFooter();
    void compactFollowsProviderCapabilities();
    void usageLimitsPopover();
    void usageScalesToTheTeamsLimit_data();
    void usageScalesToTheTeamsLimit();
    void claudeUsageBudget();
    void runtimeUsageFoldsCostDetails_data();
    void runtimeUsageFoldsCostDetails();
    void apiKeyUsageShowsCostDetailsOpen();
    void usageLimitsFollowConversationProvider();
    void backgroundTaskBar();
    void managedTaskNeverShowsCleanupToTheUser();
    void managedTaskOutputFencesRequestsAndKeepsCursors();
    void managedTaskWaitIsShown();
    void managedTaskOutputRetriesAfterReadError();
    void managedGitHubTaskShowsItsRun();
    void managedTaskStatesRender_data();
    void managedTaskStatesRender();
    void managedTaskHeaderTracksStatus();
    void heldMessageRequiresExplicitClickAndFencesDuplicates();
    void heldMessageNoticeRendersInTranscript();
    void atlasResultsUseExplicitCompletedLinks();
    void atlasResultCardFencesChangedWorktrees();
    void atlasResultsAcceptDrivePaths();
    void screenshotPathsWithDriveLettersKeepThumbnails();
    void webSearchLabelsAndAnimation();
    void activityGalleryLoadsInBatches();
    void browserEvidenceStaysVisible_data();
    void browserEvidenceStaysVisible();
    void activityIconsFollowTheMock_data();
    void activityIconsFollowTheMock();
    void browserStepsReadAsTheMock_data();
    void browserStepsReadAsTheMock();
    void browserStepsCollapseAroundEvidence_data();
    void daemonGroupScreenshotsOpenTheLightbox();
    void daemonGroupStepsKeepTheirRowsAsTheGroupGrows();
    void browserStepsCollapseAroundEvidence();
    void showBrowserSitsOnTheLatestBrowserRow();
    void fileChangesStayCompactInsideExpandedGroup();
    void fileStepsOpenTheirDiffInline();
    void claudeEditOpensItsDiffInline();
    void sentAgentMessageReadsAsTheMockNote();
    void incomingAgentCardsClampAndExpand();
    void backgroundTaskWakesRenderAsNotices();
    void backgroundTaskWakesSeparateAnswers();
    void internalStepsAreNotDrawn();
    void turnActivityFollowsTheSharedFixture();
    void agentCardEvidence();
    void teamMessagesReadAsTheirBlocks();
    void teamBlockOpensItsTask();
    void unknownTeamMessageStaysText();
    void settledApprovalsReadAsTheirOutcome();
    void capacityErrorOffersAnotherModel();
    void silentProviderReadsAsTheMocksError();
    void providerSetupHoldsTheMessageUntilTheProviderWorks();
    void aRetiredProviderKeepsTheMessageAndIsNoChoice();
    void aHeldMessageGoesWithItsDraft();
    void providerSetupClosesTheTurnTheProviderEnded();
    void claudeSignOutGuidesWithoutHoldingTheMessage();
    void modelPickerOpensTheProviderSetupGuide();
    void aNewConversationStartsOnAProviderTheMachineHas();
    void aProviderWithoutAModelShowsItsDefault();
    void theGrokGuideNamesItsVendorsTerms();
    void theLimitGuideNamesTwoAgents();
    void anOlderEnginesRetiredModelsAreLeftOut();
    void everySetupStateRendersInBothThemesAndZooms();
    void trimmedTurnOpensStorageSettings();
    void compactionReadsAsAnEventLine();
    void activityOperationSemantics();
    void semanticCommandLabelsStayExpandable();
    void longCommandTitleStaysInsideColumn();
    void transcriptAtlasLayout();
    void describedCommandsReadAboveTheirCommand();
    void readRowTitleOpensTheFileAtItsLine();
    void retainedCommandNoticeRemainsVisible();
    void retainedFileDiffNoticeRemainsVisible();
    void compactedItemsSayWhatWasTrimmed();
    void retainedToolTextNoticeRemainsVisible_data();
    void retainedToolTextNoticeRemainsVisible();
    void transcriptRendererInteractionMatrix();
    void transcriptRendererInteractionMatrix_data();
    void transcriptArtifactSafetyAndExport();
    void messageModelUpdatesIncrementally();
    void expiredQuestionsLeaveNoTranscriptRow();
    void chunksPathologicalAssistantMessages();
    void appendDuringGiantRenderKeepsRows();
    void transcriptModelDeduplicatesPagesAndBoundsPayloads();
    void presentationGroupingIsDerivedAndDeterministic();
    void coalescesStreamingDeltas();
    void normalizesTranscriptV2();
    void normalizesTypedTranscriptCorpus();
    void userMessageShowsTheImagesItWasSentWith();
    void localImageActivityRendersRetainedMediaAfterSourceCleanup();
    void mergesLiveAndReplayTranscriptLifecycle();
    void sanitizesTranscriptPayloads();
    void coversVersionedTranscriptCorpus();
    void streamsLiveCommentary();
    void paginatesConversationHistory();
    void prependingAndStreamingKeepMessageAnchor();
    void prependingAndStreamingKeepMessageAnchor_data();
    void wheelStopsTailFollowing();
    void scrollingWhileStreamingKeepsReadingPosition();
    void scrollingWhileStreamingKeepsReadingPosition_data();
    void boundedWheelStabilizationPreservesContinuedAndReverseInput();
    void notchedWheelGlidesItsFullDistance();
    void prependKeepsVisibleDelegates();
    void windowTrimAboveKeepsReadingRow_data();
    void windowTrimAboveKeepsReadingRow();
    void resizeKeepsRowsFromOverlapping();
    void jumpToLatestFromFarAboveShowsNoScroll();
    void positionIndicatorIgnoresLoadedPages();
    void widthReflowKeepsReadingAnchor();
    void imageAttachmentReservesHeight();
    void messageImageSizeRejectsNonRegularFiles();
    void programmaticScrollAfterWheelIsNotUndone();
    void streamingRefreshDuringWheelKeepsPosition();
    void measuredHeightsAreReusedPerWidth();
    void historyPrefetchChainsThroughLongHistoryWithMomentum();
    void streamingTableKeepsReadingParagraph();
    void streamingTableKeepsReadingParagraph_data();
    void compactionLifecycleAndCommand();
    void answersAgentQuestionsSequentially();
    void questionCardSingleClickAndFreeText();
    void decisionCardUsesOneExplicitActionAndKeepsComposer();
    void teamDecisionCardShowsTheBoardDecision();
    void directModeAutoApprovesOnlyInjectedBrowserTools();
    void preservesQuestionDraftsAcrossScope();
    void presentsStateAxesIndependently();
    void linksFileReferencesInInlineCode();
    void mermaidFillsGetReadableLabels();
    void sidebarDividerRemainsResizable();
    void sidebarMatchesMockAtEveryZoom();
    void largeWorktreeCatalogDoesNotCreateSidebarRail();
    void exposesUiInteractions();
    void streamsAndKeepsSessionsByWorktree();
    void missingWorktreeKeepsHistoryAndCanStop();
    void missingWorktreeRestoresSavedAndDaemonSessions();
    void restoresMetadataBeforeDaemonDiscovery();
    void teamMemberTitlesFollowTheDaemon();
    void selectingColdDaemonConversationShowsChatRestoreState();
    void runningCheckoutsIncludeExecutionWorktrees();
    void configuredTurnsAndAttachments();
    void doesNotShowEmptyJsonWhenTurnFailsAfterError();
    void renamesAndRestoresConversations();
    void persistsConversationConfiguration();
    void reportsConversationContextWindow();
    void reportsPlanLimitsAndDropsWindowsThatAlreadyReset();
    void persistsComposerDraftByConversation();
    void keepsEachMachinesSavedStateApart();
    void keepsEachMachinesDeletionsAndSkillsApart();
    void hydratesSavedConversationOnSelection();
    void steersRunningTurn();
    void keepsSteeringDrafts();
    void copiesConversationTranscript();
    void runningIndicatorDoesNotOverlapLastCommand();
    void runningGroupHeadingFollowsItsLatestStep();
    void groupHeadingEndsWithTheTurnNotBetweenSteps();
    void streamingResponseStaysAnchoredAboveRunStatus();
    void restoresConversationScrollPosition();
    void boundsWarmConversationRenderCache();
    void streamingPreservesReadingPosition();
    void streamingPreservesReadingPosition_data();
    void promotesConversationWhenAgentStarts();
    void animatesRunningConversationStatus();
    void workingIndicatorClockLifecycle();
    void formatsStreamingText();
    void inlineImageIsResolvedAndPainted();
    void transcriptDayDividersUseJournalDates();
    void userTurnLeadsWithOriginAndImages();
    void imageViewerOpensTheRowsImages();
    void transcriptNoticesUseRuntimeState();
    void turnEndListsTheTurnsChangedFiles();
    void turnEndShowsTheTurnsWorkReport();
    void forgottenItemsReadStaleAndDoNotNeedYou();
    void duplicatesHideAndOldFinishedItemsFold();
    void turnEndReportSurvivesAHistoryPageSplit();
    void workReportGroupsAcceptAnyName();
    void workReportPaneFollowsItsConversation();
    void workReportShowsCurrentRequestAndOutstandingItems();
    void runningTurnKeepsWorkReportPending();
    void workReportCapturesMatchTheMock();
    void changesPaneListsTheWorktreeChanges();
    void retryResendsTheLatestFailedPrompt();
    void opensInlineMarkdownLinks();
    void linksInlineCodeOnceFilesAreListed();
    void userMessageBubbleIgnoresUnavailableImage();
    void userBubbleFitsShortTextAndWrapsLongText();
    void compactCodeBlocks();
    void compactCodeBlocks_data();
    void markdownHeadingsAndInlineCodeStayNearBodySize();
    void reopenedRowFormatsItsDocumentOnce();
    void conversationColumnFollowsConfiguredWidth();
    void pastesImagesAndOpensIndividualFiles();
    void welcomeSitsInTheViewport();
    void welcomeScrollsToEveryStarter_data();
    void welcomeScrollsToEveryStarter();
    void composerPreview();
    void composerFormattingSettles();
    void composerPlaceholderTracksCaret();
    void worktreeHeaderKeepsLabelVisible();
    void permissionMenuFitsSmallZoomedWorkspace();
    void tooltipsFollowDesignSystem();
    void measurementTimerStopsAndRestartsForNewRows();
    void transcriptFrameAnimationsStopOnTheirOwn();
    void minimizedWindowReleasesTheWorkingClock();
    void agentQmlUsesBoundedAnimationsAndKitPrimitives();
    void contextMenuFollowsDesignSystem();
    void conversationMenusOfferFork();
    void hiddenConversationReferenceTakesNoKeyFocus();
    void agentMentionsCompleteConversations();
    void teamMemberHeaderHasNoRole();
    void roundStartReadsItsHandover();
    void usageNamesTheTeamMembersLimit_data();
    void usageNamesTheTeamMembersLimit();
    void usageFollowsTheTeamsLimit_data();
    void usageFollowsTheTeamsLimit();
    void composerNamesTheTeamsProviderSwitch();
    void headerKeepsTitleAndBranchOnly_data();
    void headerKeepsTitleAndBranchOnly();
    void selectsModelsInUnifiedPicker();
    void restoresStoredConversationModelInsteadOfCatalogDefault();
    void prefetchesModelsWhenAgentBecomesAvailable();
    void liveCodexSmoke();
    // Transcript UX phase 5.
    void activityGroupRolesUpdateIncrementally();
    void activityGroupToggleKeepsReadingAnchor();
    void streamedActivityJoinsGroupWithoutReset();
    void activityGroupCopyIncludesMembers();
    void copiesMessageSourcesAndCodeBlocks();
    void streamingCodeWaitsForCopyChromeBehindASteer();
    void steerDoesNotEndTheAnswerAndAStoppedAnswerSaysSo();
    void copiesMouseSelectionWithShortcut();
    void listCodeBlocksStayInTheirItem();
    void fencedCodeBlockSources();
    void conversationCopyWhileRunning();
    void findCountsNavigatesAndExpandsGroups();
    void findSearchesOlderHistoryWithinBound();
    void messagesExposeAccessibleSemantics();
    void keyboardNavigatesMessagesAndGroups();
    void jumpToLatestCountsNewMessages();
    void collapsedGroupDelegateCost();
    void activityGroupKeyStableAcrossPagingAndTrims();
    void anchorKeysResolveToVisibleRows();
    void readerHeldWhenPrependTakesOverGroupLeader();
    void warmSwitchLaysOutTheActiveConversation();
    void approvalCardStaysOutsideCommandGroup();
    void groupExpansionSurvivesPagingAndIsPruned();
    void expandedGroupHangsUnderRail();
    void runningIndicatorLinesUpWithTheRows_data();
    void runningIndicatorLinesUpWithTheRows();
    void activityStepsReadAsTheMock();
    void findIgnoresUnrelatedHistoryStateUpdates();
    void findGoesToLastResultWhenAnchorTrimmed();
    void findResultsRefreshOnModelChanges();
    void newMessageBadgeIgnoresNewerPagesAndMergedActivity();
};

namespace agent_workspace_test {

inline faifocode::ThemePalette testPalette() { return faifocode::currentThemePalette(); }

// The image viewer's own window, over the desktop's window (it is not the Quick window).
inline QWindow* imageWindow(QObject* root) {
    return qobject_cast<QWindow*>(root->findChild<QObject*>(QStringLiteral("imageWindow")));
}

inline QQuickItem* findVisualItem(QQuickItem* item, const QString& name) {
    if (item->objectName() == name) {
        return item;
    }
    for (auto* child : item->childItems()) {
        if (auto* match = findVisualItem(child, name)) {
            return match;
        }
    }
    return nullptr;
}

// Pooled delegates keep hidden copies; only a visible item is on screen.
inline QQuickItem* findVisibleItem(QQuickItem* item, const QString& name) {
    if (!item->isVisible())
        return nullptr;
    if (item->objectName() == name)
        return item;
    for (auto* child : item->childItems()) {
        if (auto* match = findVisibleItem(child, name))
            return match;
    }
    return nullptr;
}

} // namespace agent_workspace_test
