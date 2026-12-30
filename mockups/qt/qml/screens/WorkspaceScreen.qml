// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import "../agents"
import FaifoCodeMock.Native

// Agent Workspace: the conversation's 44 px header, its transcript, background tasks and the
// composer, with an optional details pane (changes and Atlases) on the right. The header's
// Git | Editor | Chat switch moves the conversation to the right instead, as Edit an Atlas
// lays out its AI Chat: Editor puts the explorer and the content tabs in the middle, Git the
// worktree's changes and their diff.
Item {
    id: screen

    property Item toastCoordinateSpace: null
    readonly property real toastBottomAvoidance: {
        if (!composerBar.visible || !toastCoordinateSpace)
            return 0
        // Track ancestor geometry explicitly, then map into the toast parent's space.
        for (let item = composerBar; item; item = item.parent) {
            item.y; item.height; item.scale; item.rotation
        }
        for (let item = toastCoordinateSpace; item; item = item.parent) {
            item.y; item.height; item.scale; item.rotation
        }
        return Math.max(0, toastCoordinateSpace.height
                        - composerBar.mapToItem(toastCoordinateSpace, 0, 0).y)
    }
    required property var window
    property bool detailsOpen: false
    // Each conversation keeps its own view ("chat", "editor" or "git"), by number. The compact
    // window has no room for either and always shows the chat.
    property var viewModes: ({})
    readonly property string viewMode: window.compact ? "chat" : viewModes[conversation.number] || "chat"
    readonly property bool editorView: viewMode === "editor"
    readonly property bool gitView: viewMode === "git"
    // The conversation sits in the right column (Editor and Git).
    readonly property bool sideChat: editorView || gitView
    function setViewMode(mode) {
        if ((viewModes[conversation.number] || "chat") === mode)
            return
        const next = Object.assign({}, viewModes)
        next[conversation.number] = mode
        viewModes = next
        if (mode === "editor") {
            // The editor never opens empty: the conversation's first changed file.
            if (contentSession && !contentSession.tabs.length)
                detailsPane.openFile("TrailList.qml")
        } else if (mode === "chat") {
            // Back in Chat, the same documents stay open beside the transcript.
            detailsOpen = !!contentSession && contentSession.tabs.length > 0
        }
    }
    // A worktree file, from the explorer, Quick search or Source Control: it opens in the
    // Editor view.
    function openFile(name, path) {
        setViewMode("editor")
        detailsPane.openFile(name, path)
    }
    property var contentSession: null
    readonly property string detailsTab: contentSession && contentSession.current ? contentSession.current.kind : ""
    ContentTabsStore { id: contentStore }
    readonly property var conversation: window.conversation
    property string decisionFixture: ""
    readonly property string kind: browsing ? "browser" : conversation.transcript
    // Whose agent uses the browser (workflows/BrowserWatchModel): Stop there ends this turn.
    readonly property var browser: window.flows.browser
    readonly property bool browsing: browser.owner !== "" && browser.owner === conversation.number
    readonly property bool running: browsing ? browser.running : kind === "running"
    readonly property string providerId: (conversation && conversation.providerId) || "claude"
    // The provider cannot start a turn (Fixtures.providerSetup, blocking): its guide sits above
    // the composer, which keeps the draft instead of sending it.
    readonly property string setupId: {
        const id = window.providerIssues[providerId] || ""
        const setup = Fixtures.providerSetup[id]
        return setup && setup.blocking ? id : ""
    }
    readonly property var providerSetup: Fixtures.providerSetup[window.providerIssues[providerId] || ""] || null
    // A job the conversation still owns after its turn (Main.jobFor) keeps the task bar up.
    readonly property var job: window.jobFor ? window.jobFor(conversation.number) : null
    property bool showTasks: (running && !browsing) || !!job
    // That job's details, opened from its task bar row or the turn's Show job.
    property bool jobOpen: false
    onJobChanged: if (!job) jobOpen = false

    property var planRun: null
    readonly property string planState: planRun ? planRun.status : ""
    ConversationPlanStore { id: planStore }
    function syncPlan() {
        contentSession = contentStore.get(conversation.number)
        planRun = conversation && conversation.hasPlan ? planStore.get(conversation.number) : null
    }
    // A plan-* preview state replays the plan run in the transcript; opening the Plan tab
    // from the conversation keeps the conversation's own transcript.
    function openPlan(state) {
        syncPlan()
        if (!planRun) return
        if (state) {
            planRun.load(state)
            planRun.presented = true
        }
        detailsPane.openContent("plan")
        detailsOpen = true
    }
    // Header actions toggle: the open document's own action closes the pane. The Editor view
    // always shows its content, so there they only open it; from Git they open the Editor.
    function toggleContent(kind) {
        if (kind === "pullRequests") {
            if (sideChat)
                setViewMode("chat")
            openContent(kind)
            return
        }
        if (sideChat) {
            setViewMode("editor")
            openContent(kind)
        }
        else if (detailsOpen && detailsTab === kind)
            detailsOpen = false
        else
            openContent(kind)
    }
    function openContent(kind) {
        if (kind === "plan") { openPlan(""); return }
        detailsPane.openContent(kind)
        detailsOpen = true
    }
    function openRequestDiff(number) {
        detailsPane.openRequestDiff(number)
        detailsOpen = true
    }
    // Whether a conversation has this pull request's diff open.
    function readsRequest(number) { return Object.values(contentStore.sessions).some(s => s.tabs.some(t => t.id === "requestDiff:" + number)) }
    // The agent's pages come and go as tabs (workflows/BrowserWatchModel), one for each. A new one is
    // there without the focus, the current tab or a pane that the user has hidden. When a page is
    // over, only the tab in front stays, with the last picture, until the next page takes its place.
    readonly property var browserTabs: contentSession ? contentSession.tabs.filter(t => t.kind === "browser") : []
    // Show Browser is offered unless the page that the agent uses is in view.
    readonly property bool browserOffered: browsing && (browser.openPages.length > 0 || browserTabs.length > 0)
        && !(paneVisible && detailsTab === "browser" && (!browser.agentPage || contentSession.current.path === browser.agentPage))
    Connections {
        target: screen.browser
        function onOpened(id) {
            const session = contentStore.get(screen.browser.owner)
            const tabs = session.tabs.filter(t => t.kind === "browser")
            const over = tabs.find(t => t.path === id) || tabs.find(t => !screen.browser.isOpen(t.path))
            if (over) session.replace(over.id, "browser", id, screen.browser.nameOf(id))
            else if (screen.browser.windowed ? tabs.length > 0 : !screen.browser.dismissed)
                session.add("browser", id, screen.browser.nameOf(id))
        }
        function onFinished(id) {
            const session = contentStore.get(screen.browser.owner)
            if (session.currentId !== "browser:" + id || !screen.browser.seen[id]) session.close("browser:" + id)
        }
    }
    // Show Browser, on the transcript's browser row: a tab for every open page, the agent's in front.
    function showBrowser() {
        browser.dismissed = false
        browser.openPages.forEach(p => contentSession.add("browser", p.id, browser.nameOf(p.id)))
        contentSession.select(browser.agentPage ? "browser:" + browser.agentPage : browserTabs[0].id)
        detailsOpen = true
    }
    function showBrowserFlow(step, windowed) {
        contentSession.tabs = []; contentSession.currentId = ""
        detailsOpen = !windowed && step !== "hidden"
        if (step === "appeared") openContent("changes")
        browser.start(conversation.number, step, windowed)
        showTranscriptEnd()
    }
    function showTranscriptEnd() { showEnd.restart() }
    readonly property alias composer: composerBar
    function showAllPullRequests() { detailsPane.showAllPullRequests() }
    function openContentDemo(kind) {
        contentSession.tabs = []; contentSession.currentId = ""; contentSession.terminalSerial = 0
        detailsPane.openFile("TrailList.qml")
        detailsPane.openFile("TrailRow.qml")
        const first = contentSession.newTerminal()
        contentSession.patch(first, { draft: "cmake --build build" })
        const second = contentSession.newTerminal()
        contentSession.patch(second, { draft: "ctest --test-dir build" })
        openPlan("continuing")
        if (kind === "terminal") contentSession.select(second)
        if (kind === "file") detailsPane.openFile("TrailList.qml")
    }
    function planStatus(number, fallback) {
        const model = planStore.plans[number]
        // A plan that was never created leaves the conversation's own status.
        if (!model || model.status === "ready") return fallback
        if (model.active) return FaifoTheme.ConversationStatus.Working
        if (model.status === "complete") return FaifoTheme.ConversationStatus.Completed
        if (model.status === "paused") return FaifoTheme.ConversationStatus.Stopped
        return FaifoTheme.ConversationStatus.NeedsInput
    }
    onConversationChanged: {
        const keepPullRequests = detailsOpen && detailsTab === "pullRequests"
        detailsOpen = false
        syncPlan()
        ensureReview()
        if (keepPullRequests)
            openContent("pullRequests")
    }
    Component.onCompleted: syncPlan()

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function scheduleEvidenceChecks(state) { return composerBar.scheduleEvidenceChecks(state) }
    function scheduleChecks() { return composerBar.scheduleChecks() }
    function openComposerPanel(name) {
        if (name === "content-tabs") detailsPane.openTabMenu()
        // The header's Plan ring, and the Atlas action pressed twice (it closes the pane again).
        else if (name === "plan") toggleContent("plan")
        else if (name === "atlas-toggle") { toggleContent("atlas"); toggleContent("atlas") }
        else if (name === "reviewer")
            conversationHeader.openReviewerMenu()
        else
            composerBar.openPanel(name)
    }

    // Geometry of the views. Chat: the header and transcript on the left, the content pane
    // (when open) on the right half, full height. Editor and Git: the header across the screen,
    // then their content and the conversation. The content keeps at least 280 px: a narrow
    // window drops the explorer first, then narrows the conversation.
    readonly property real headerHeight: conversationHeader.implicitHeight
    readonly property real minimumContent: px(280)
    // The window's breakpoint (Main.wide): below it the explorer and the change list give up
    // 15%, from it the conversation beside them takes 20% more.
    readonly property bool wide: !window || window.wide === undefined || window.wide
    readonly property real paneListWidth: px(wide ? 248 : 211)
    readonly property real preferredChat: Math.round((wide ? 1.2 : 1) * Math.max(px(320), Math.min(px(400), width * 0.33)))
    readonly property bool explorerShown: editorView && width - paneListWidth - preferredChat - 1 >= minimumContent
    readonly property real explorerWidth: explorerShown ? paneListWidth : 0
    // Git's change list folds into a menu over the diff in the same way.
    readonly property bool changesShown: gitView && width - paneListWidth - preferredChat - 1 >= minimumContent
    readonly property real sideWidth: gitView ? (changesShown ? paneListWidth : 0) : explorerWidth
    readonly property real chatWidth: Math.max(px(240), Math.min(preferredChat, width - sideWidth - minimumContent - 1))
    readonly property real halfWidth: Math.floor((width - 1) / 2)
    readonly property bool paneVisible: editorView || (detailsOpen && !sideChat)

    // Where the header's own content starts, for --smoke's sidebar check.
    readonly property real headerStart: conversationHeader.start

    ConversationHeader {
        id: conversationHeader
        width: screen.sideChat ? screen.width : chatColumn.width
        window: screen.window
        conversation: screen.conversation
        planRun: screen.planRun
        detailsOpen: screen.paneVisible
        viewMode: screen.viewMode
        onToggleDetails: tab => screen.toggleContent(tab)
        onViewModeRequested: mode => screen.setViewMode(mode)
    }

    ExplorerPane {
        visible: screen.explorerShown
        y: screen.headerHeight
        width: screen.explorerWidth
        height: screen.height - y
        window: screen.window
        current: screen.contentSession && screen.contentSession.current
                 && screen.contentSession.current.kind === "file" ? screen.contentSession.current.title : ""
        onFileActivated: (name, path) => screen.openFile(name, path)
    }

    // Git: the worktree's changes and the selected file's diff; Open file goes to the Editor.
    // The user's notes on that diff go to a conversation (workflows/DiffReviewModel).
    readonly property var review: window.flows.review
    readonly property string reviewKey: review.keyFor(window.repository, conversation.worktree)
    readonly property alias sourceControl: sourceControl
    function ensureReview() {
        if (gitView)
            window.flows.openReview(window.repository, conversation, window.navigator.sampleChanges())
    }
    onGitViewChanged: ensureReview()
    // A cleaned up worktree takes its diff with it, also under an open Git view.
    readonly property bool reviewMissing: gitView && !review.setOf(reviewKey)
    onReviewMissingChanged: if (reviewMissing) Qt.callLater(ensureReview)
    SourceControlScreen {
        id: sourceControl
        listShown: screen.changesShown
        branch: screen.conversation.worktree
        review: screen.review
        reviewKey: screen.reviewKey
        worktreeGone: screen.window.flows.isGone(screen.window.repository, screen.conversation.worktree)
        visible: screen.gitView
        y: screen.headerHeight
        width: screen.width - screen.chatWidth - 1
        height: screen.height - y
        window: screen.window
        listWidth: screen.paneListWidth
    }

    // The transcript and the composer: the middle in Chat, the right column in Editor and Git.
    ColumnLayout {
        id: chatColumn
        x: screen.sideChat ? screen.width - width : 0
        y: screen.headerHeight
        width: screen.sideChat ? screen.chatWidth
             : screen.detailsOpen ? screen.width - 1 - screen.halfWidth : screen.width
        height: screen.height - y
        clip: true
        spacing: 0

        Basic.ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            // --scroll: start the transcript part of the way down, for review captures.
            Timer {
                running: Mock.initialScroll >= 0
                interval: 250
                onTriggered: scroll.contentItem.contentY = Mock.initialScroll
                             * Math.max(0, scroll.contentItem.contentHeight - scroll.height)
            }

            // After the layout has settled, as the app scrolls to a new message.
            Timer {
                id: showEnd
                interval: 60
                onTriggered: scroll.contentItem.contentY = Math.max(0, scroll.contentItem.contentHeight - scroll.height)
            }

            Column {
                width: scroll.availableWidth
                Loader {
                    active: !!screen.planRun && screen.planRun.presented
                    visible: active
                    width: parent.width
                    sourceComponent: ConversationPlanTranscript {
                        window: screen.window
                        run: screen.planRun
                    }
                }
                Loader {
                    active: screen.window.scheduledTranscript
                    visible: active
                    width: Math.min(parent.width - FaifoTheme.px(48, FaifoTheme.zoom), FaifoTheme.px(760, FaifoTheme.zoom))
                    anchors.horizontalCenter: parent.horizontalCenter
                    sourceComponent: ScheduleRunMessage { window: screen.window }
                }
                Transcript {
                    id: transcript
                    decisionFixture: screen.decisionFixture
                    visible: !screen.window.scheduledTranscript && (!screen.planRun || !screen.planRun.presented)
                    width: parent.width
                    window: screen.window
                    kind: screen.kind
                    changesOpen: screen.paneVisible && screen.kind === "activity"
                    reportOpen: screen.paneVisible && screen.detailsTab === "report"
                    conversation: screen.conversation
                    onOpenDetails: tab => screen.openContent(tab)
                }
                WorkflowTranscript {
                    id: workflowTranscript
                    visible: transcript.visible && implicitHeight > 0
                    width: parent.width
                    window: screen.window
                    conversation: screen.conversation
                    browserOffered: screen.browserOffered
                    onBrowserRequested: screen.showBrowser()
                    // What the user just sent or opened is at the end; show it.
                    onGrew: showEnd.restart()
                }
            }
        }

        // The composer column matches the transcript's reading width.
        Column {
            Layout.fillWidth: true
            Layout.bottomMargin: screen.px(12)
            spacing: screen.px(8)

            FaifoTaskBar {
                id: tasks
                visible: screen.showTasks && tasks.tasks.length > 0
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width - screen.px(48), screen.px(760))
                tasks: screen.job ? screen.job.tasks : Fixtures.backgroundTasks
                onStopRequested: index => {
                    const next = tasks.tasks.slice()
                    next[index] = Object.assign({}, next[index],
                                                { status: FaifoTheme.TaskStatus.Stopped,
                                                  meta: "Stopped" })
                    tasks.tasks = next
                    screen.window.notify("Stopped " + next[index].title)
                }
                onDismissRequested: index => tasks.tasks = tasks.tasks.filter((t, i) => i !== index)

                // The kit's row has no open action yet: a tap on the row, left of its
                // Stop or Dismiss button, opens the job (JobDetail).
                HoverHandler {
                    enabled: !!screen.job
                    cursorShape: Qt.PointingHandCursor
                }
                TapHandler {
                    enabled: !!screen.job
                    onTapped: point => {
                        if (point.position.y > tasks.toggleRecipe.height
                                && point.position.x < tasks.width - screen.px(40))
                            screen.jobOpen = !screen.jobOpen
                    }
                }
            }

            JobDetail {
                visible: screen.jobOpen && !!screen.job
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width - screen.px(48), screen.px(760))
                window: screen.window
                job: screen.job
                onCloseRequested: screen.jobOpen = false
            }

            // A new worktree in its conversation, and every setup that runs or waits for the user.
            WorktreeSetupBar {
                readonly property var setup: screen.window.flows.setup
                created: setup.latest && setup.latest.repo === screen.window.repository
                         && setup.latest.conversation === screen.conversation.number ? setup.latest : null
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width - screen.px(48), screen.px(760))
                onOpened: screen.window.navigator.askBuild(created)
                onDismissed: setup.latest = null
            }
            Repeater {
                model: screen.window.flows.setup.runs.length
                WorktreeSetupBar {
                    required property int index
                    run: screen.window.flows.setup.runs[index] || null
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Math.min(parent.width - screen.px(48), screen.px(760))
                    onOpened: screen.window.dialogs.createWorktree.openRun(run.id)
                    onDismissed: screen.window.flows.setup.forget(run.id)
                }
            }

            Loader {
                active: screen.setupId !== "" && !screen.window.hiddenSetups[screen.providerId]
                visible: active
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width - screen.px(48), screen.px(760))
                sourceComponent: ProviderSetupCard {
                    setupId: screen.setupId
                    window: screen.window
                    canHide: true
                }
            }

            Loader {
                active: screen.window.installState !== ""
                visible: active
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width - screen.px(48), screen.px(760))
                sourceComponent: AgentInstallCard {
                    window: screen.window
                    // The composer and the row under it stay whole on a short window.
                    maximumHeight: chatColumn.height - composerBar.implicitHeight - screen.px(28)
                }
            }

            ComposerBar {
                id: composerBar
                // The Editor and Git views' column is narrow, as Edit an Atlas's AI Chat.
                compact: screen.sideChat
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width - screen.px(48), screen.px(760))
                window: screen.window
                busy: screen.running || (!!screen.planRun && screen.planRun.presented && screen.planRun.active)
                onMessageSubmitted: text => transcript.replyToDecision(text)
                onStopRequested: {
                    if (screen.planRun && screen.planRun.presented) screen.planRun.stop()
                    if (screen.browsing) screen.browser.stop()
                }
                // The conversation's provider and model, when its fixture names them.
                provider: screen.providerId
                blocked: screen.setupId !== ""
                setup: screen.providerSetup
                model: (screen.conversation && screen.conversation.model) || "Opus 5.5"
                effort: (screen.conversation && screen.conversation.effort) || "Medium"
                placeholder: blocked ? "Write your message now; it sends once " + providerLabel + " is set up"
                           : screen.kind === "welcome" ? "Describe what you want to build…"
                           : "Message " + providerLabel + "…"
            }
        }
    }

    // The rule between the conversation and the content.
    Rectangle {
        visible: screen.paneVisible || screen.gitView
        x: screen.sideChat ? chatColumn.x - 1 : chatColumn.width
        y: screen.sideChat ? screen.headerHeight : 0
        width: 1
        height: screen.height - y
        color: FaifoTheme.t.panelBorder
    }

    DetailsPane {
        id: detailsPane
        reportEvidence: screen.kind === "report"
        visible: screen.paneVisible
        // Chat: half of the workspace beside the rule, so the pane matches the conversation's
        // width. Editor: everything between the explorer and the conversation.
        x: screen.editorView ? screen.explorerWidth : screen.width - width
        y: screen.editorView ? screen.headerHeight : 0
        width: screen.editorView ? screen.width - screen.explorerWidth - screen.chatWidth - 1
                                 : screen.halfWidth
        height: screen.height - y
        window: screen.window
        planRun: screen.planRun
        session: screen.contentSession
        pullRequestConversation: screen.conversation.number
        pullRequestScope: "Conversation · #" + screen.conversation.number + " " + screen.conversation.title
        closeText: screen.editorView ? "Back to the chat view" : "Hide content pane"
        onPlanRequested: screen.openPlan("")
        onCloseRequested: {
            if (screen.editorView)
                screen.setViewMode("chat")
            screen.detailsOpen = false
        }
    }
}
