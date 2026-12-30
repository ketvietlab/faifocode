// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import "agents/AgentInstalls.js" as Installs
import FaifoCodeMock.Native
import "parts/TerminalSamples.js" as TerminalSamples
import "schedules/ScheduleRules.js" as ScheduleRules
import "schedules/ScheduleSamples.js" as ScheduleSamples
import "shell/MachineSamples.js" as MachineSamples

// The FaifoCode Pro window: the sidebar and the current screen, with the app-wide overlays
// (Quick search, the repository picker, dialogs and toasts).
Basic.ApplicationWindow {
    id: app

    // Screens, in sidebar order. A state follows a slash: "workspace/welcome".
    readonly property var screenIds: [
        "schedules", "schedules/empty", "schedules/failure", "schedules/team",
        "workspace/scheduled", "workspace/schedule-failure", "workspace/schedule-new", "workspace/schedule-repeat", "workspace/schedule-ready", "workspace/schedule-existing", "teams/scheduled", "teams/recurring",
        "workspace/plan-ready", "workspace/plan-planning", "workspace/plan-running", "workspace/plan-continuing", "workspace/plan-blocked", "workspace/plan-paused", "workspace/plan-limit", "workspace/plan-complete",
        "workspace/content-tabs", "workspace/content-terminal", "workspace/content-file", "workspace/editor", "workspace/git",
        "workspace", "workspace/welcome", "workspace/running", "workspace/question",
        "workspace/error", "workspace/atlas", "workspace/details", "workspace/report",
        "workspace/report-running", "workspace/report-details", "workspace/claude",
        "workspace/pull-requests", "teams/pull-requests",
        "workspace/decision", "workspace/decision-long", "workspace/decision-pending",
        "workspace/decision-error", "workspace/decision-answered", "workspace/decision-declined",
        "workspace/decision-custom", "workspace/decision-expired",
        "workspace/codex", "workspace/cursor", "workspace/turn-report", "editor", "editor/terminal",
        "editor/send-menu", "editor/send-picker", "editor/send-empty", "workspace/terminal-attachment", "workspace/terminal-attachment-preview",
        "editor/markdown", "editor/markdown-source", "editor/samples",
        "changes", "brand", "teams", "teams/board", "teams/task", "teams/large", "teams/two-reviewers", "teams/empty", "teams/ready", "teams/paused",
        // What the team sends into its members' conversations (#468, TranscriptFixtures.team*).
        "workspace/team-assignment", "workspace/team-digest", "workspace/team-review",
        "workspace/team-verdict", "workspace/team-decision",
        "workspace/team-nudge", "workspace/team-stall",
        // A member's turn ended on a managed job it still owns (Fixtures.jobStates, ADR 0127 §7a).
        "workspace/job-running", "workspace/job-queued", "workspace/job-attention", "workspace/job-woke",
        // A team leader's branch, which cannot be chosen under the composer (specs/003).
        "workspace/branch-locked",
        // Every machine in one sidebar (specs/003, MachineSamples.js).
        "workspace/machines", "workspace/machines-reconnecting", "workspace/machines-offline",
        "workspace/machines-update", "workspace/machines-empty", "workspace/machines-folded", "workspace/machines-long",
        "workspace/machines-relay", "workspace/machines-elsewhere",
        "connections", "connections/devices", "connections/machines", "connections/no-activity", "connections/signed-out",
        "connections/expired", "connections/sign-in", "settings", "settings/typography", "settings/account",
        "settings/browser", "settings/browser-window-off", "settings/browser-window-on",
        "settings/browser-window-unavailable", "settings/computer", "settings/providers", "settings/archived",
        "settings/updates", "settings/storage", "workspace/storage-warning", "atlas", "atlas/sync", "mobile-picker", "workspace/compact",
        // Provider setup (Fixtures.providerSetup): the provider cannot start a turn, or ended one.
        "workspace/setup-cli-missing", "workspace/setup-cli-outdated", "workspace/setup-signed-out",
        "workspace/setup-claude-signed-out", "workspace/setup-sidecar-missing", "workspace/setup-expired",
        "workspace/setup-key-rejected", "workspace/setup-limit", "workspace/setup-capacity",
        "workspace/setup-plan-blocked", "settings/providers-setup"
    ].concat(Installs.states.map(key => "workspace/install-" + key),
             Installs.states.filter(key => key !== "none").map(key => "settings/install-" + key),
             navigator.screenIds)
    // One store for those flows, so what happens in one shows in the others.
    readonly property WorkflowStore flows: WorkflowStore {}
    Connections {
        target: app.flows.review
        function onDelivered(worktree, batch) {
            app.notify((batch.count === 1 ? "1 note" : batch.count + " notes") + " sent to @agent/" + batch.target)
        }
    }
    readonly property WorkflowNavigator navigator: WorkflowNavigator {
        app: app; store: app.flows; workspace: workspace; teams: teams
    }
    readonly property string planningState: workspace.planState
    function planStatus(number, fallback) { return workspace.planStatus(number, fallback) }
    property string screen: "workspace"
    // The terminal below the editor (editor/terminal).
    property bool editorTerminal: false
    // A file the editor opens (editor/markdown), and whether Markdown shows its source.
    readonly property var planningDocuments: teams.planningDocuments
    readonly property var planningReferences: ({
        "docs/decisions/onboarding-scope.md": "# Onboarding scope reference\n\nKeep existing customer data unchanged. This reference does not approve the plan."
    })
    function openPlanningDocument(path) {
        editorFile = path
        editorSource = false
        editor.setMarkdownMode("preview")
        screen = "editor"
    }
    function checkExistingPlanningTab(path, markdown) {
        if (screen !== "editor" || editor.current === path || !editor.tabs.includes(path))
            return false
        editor.openFile(path)
        return editor.source === markdown
    }
    function openPlanningReference(kind, round) {
        if (kind === "decision" && planningReferences[round.decision] !== undefined) {
            openPlanningDocument(round.decision)
        } else if (kind === "atlas" && round.atlas && !round.missingAtlas) {
            showScreen("atlas")
        } else {
            notify("Reference unavailable in this fixture. The Markdown plan is still available.")
        }
    }
    function openPlanningLeader(repositoryName, leader, teamName, goal, round) {
        openConversation(repositoryName, Object.assign({}, leader, {
            title: "Planning round " + round.number + " · " + teamName,
            worktree: round.branch,
            transcript: "team-planning",
            planningContext: { number: round.number, path: round.path, goal: goal, branch: round.branch, pr: round.pr },
            hasPlan: false
        }))
        workspace.setViewMode("chat")
    }
    property string editorFile: ""
    property bool editorSource: false
    property string settingsTab: "appearance"
    property bool chromeWindowEnabled: false
    property bool chromeWindowUnavailable: false
    // The KetSuite account that Connections needs; signed out shows its welcome
    // (connections/signed-out), and an expired login also says why (connections/expired).
    property bool signedIn: true
    property bool signInExpired: false
    property var conversation: Fixtures.repositories[0].conversations[0]
    property string repository: Fixtures.repositories[0].name
    // The machines whose repositories the sidebar lists: this one, then those reached over SSH
    // (specs/003). `machineSample` is the review state, one of workspace/machines*.
    property string machineSample: ""
    readonly property var otherMachines: MachineSamples.machines(machineSample, FaifoTheme.ConversationStatus)
    readonly property var machineList: [{ id: "local", name: "This Mac", route: "", status: "connected",
                                          repositories: repositoryNames.map(name => ({ key: name, name: name })) }]
        .concat(otherMachines.map(m => Object.assign({}, m, {
            repositories: m.repositories.map(r => ({ key: m.id + "/" + r.name, name: r.name })) })))
    // The machine that holds a repository, by the repository's key.
    function machineOf(key) {
        return machineList.find(m => m.repositories.some(r => r.key === key)) || machineList[0]
    }
    property bool updateReady: true
    // The journal is over its size limit (settings/storage, workspace/storage-warning); the
    // sidebar warns until it is compacted.
    property bool storageWarning: false
    // Each provider's setup state (a Fixtures.providerSetup key), or "" when it is ready.
    property var providerIssues: ({ codex: "", claude: "", cursor: "" })
    // The self-install card (agents/AgentInstalls.js): its state, or "" when it is off, and the
    // agent it is about.
    property string installState: ""
    property string installAgent: "codex"
    // Providers whose guide the user hid above the composer; a new setup state shows it again.
    property var hiddenSetups: ({})
    // Paired devices have done something on this Mac (connections); none yet in
    // connections/no-activity.
    property bool remoteActivity: true
    // Teams (concept): folders in the sidebar; a team's name opens its page (teams).
    readonly property var teamList: teams.teams
    readonly property string currentTeam: teams.team ? teams.team.id : ""
    function openTeam(id) {
        teams.showTeam(id)
        screen = "teams"
    }
    // The sidebar's team actions. Each shows the team's page behind its dialog.
    function newTeam(repositoryName) {
        screen = "teams"
        teams.startNewTeam(repositoryName)
    }
    // With a number, that conversation joins as a developer; without, Add a member opens.
    function addTeamMember(id, number) {
        if (number) {
            teams.join(id, number)
            return
        }
        screen = "teams"
        teams.startAddMember(id)
    }
    function deleteTeam(id) {
        screen = "teams"
        teams.startDelete(id)
    }
    function removeTeamMember(id, number) {
        screen = "teams"
        teams.startRemove(id, number)
    }
    // A team block's Open T-n: the task on its team's page.
    function openTeamTask(taskId) {
        teams.showTeam(Fixtures.teams[0].id)
        screen = "teams"
        teams.showTask(taskId)
    }
    // Which member reads which team block: the developer, the leader, the reviewer, the owner.
    readonly property var teamTranscripts: ({ "team-assignment": "8213", "team-digest": "4821",
                                              "team-review": "4583", "team-verdict": "8215",
                                              "team-decision": "4821", "team-nudge": "8213",
                                              "team-stall": "4821" })
    // The workspace/job-* state shown, and the job of its owner (Fixtures.jobStates).
    property string jobState: ""
    function jobFor(number) {
        return jobState && number === Fixtures.jobOwner ? Fixtures.jobStates[jobState] : null
    }
    function showJob() { workspace.jobOpen = true }
    function openTeamMember(id, number) {
        teams.showTeam(id)
        teams.openConversation(number)
    }
    // Conversations the mock started (New team, Add member), by repository, beside the
    // fixtures' own. They outlive the team that started them.
    property var started: ({ [Fixtures.repositories[0].name]: [Object.assign({}, Fixtures.repositories[0].conversations[0], {
        number: "8116", title: "Retry Linux build check", transcript: "short", providerId: "codex", provider: "Codex",
        status: FaifoTheme.ConversationStatus.Completed, hasPlan: false
    })].concat(ScheduleSamples.waitingTeam(Fixtures.teams[0]).members.map(m => Object.assign({}, Fixtures.repositories[0].conversations[0], {
        number: m.number, title: m.title, transcript: "welcome", status: FaifoTheme.ConversationStatus.NotStarted, hasPlan: false
    }))) })
    property int startedCount: 0
    function providerName(id) {
        const provider = Fixtures.providers.find(p => p.id === id)
        return provider ? provider.label : ""
    }
    function conversationsOf(repository) {
        const remote = otherMachines.find(m => repository.startsWith(m.id + "/"))
        const fixture = remote ? remote.repositories.find(r => remote.id + "/" + r.name === repository)
                               : Fixtures.repositories.find(r => r.name === repository)
        const all = flows.placed(repository, (fixture ? fixture.conversations : []).concat(started[repository] || []))
        // The turn that uses the browser ends or stops there (workflows/BrowserWatchModel).
        const browser = flows.browser
        const Status = FaifoTheme.ConversationStatus
        return !browser.owner ? all : all.map(c => c.number !== browser.owner ? c : Object.assign({}, c, {
            status: browser.running ? Status.Working : browser.stopped ? Status.Stopped : Status.Completed }))
    }
    // The fixtures' repositories, then others where a conversation was started.
    readonly property var repositoryNames: Array.from(new Set(Fixtures.repositories.map(r => r.name).concat(Object.keys(started))))
    // Fixture numbers can repeat across repositories; name the repository to be exact.
    function findConversation(number, repositoryName) {
        for (const name of repositoryNames.filter(name => !repositoryName || name === repositoryName)) {
            const match = conversationsOf(name).find(c => c.number === number)
            if (match)
                return { repository: name, conversation: match }
        }
        return null
    }
    // A new conversation with nothing sent yet; `agent` is { id, label, model, effort }.
    function startConversation(repository, title, agent) {
        let blank = null
        for (const r of Fixtures.repositories)
            blank = blank || r.conversations.find(c => c.transcript === "welcome")
        let number = ""
        do {
            number = String(6101 + 7 * startedCount++)
        } while (findConversation(number))
        const conversation = Object.assign({}, blank || {}, {
            number: number, title: title, transcript: "welcome",
            status: FaifoTheme.ConversationStatus.NotStarted,
            provider: agent.label, providerId: agent.id, model: agent.model, effort: agent.effort })
        const next = Object.assign({}, started)
        next[repository] = (next[repository] || []).concat([conversation])
        started = next
        return conversation
    }
    // Run by --smoke after a pointer dragged a conversation onto a team's folder.
    function prepareTeamDrag() { sidebar.foldTeamsExcept("release") }
    function teamDragPoints() { return sidebar.dragCheckPoints("9410", "release") }
    // Run by --smoke at each zoom: the toggle clears the sidebar's switch, and with the
    // sidebar hidden the header starts after it.
    function sidebarChecks() {
        const failures = []
        const toggleRight = sidebarToggle.mapToItem(null, sidebarToggle.width, 0).x
        const switcher = sidebar.destinationSwitch
        if (switcher.mapToItem(null, 0, 0).x < toggleRight + FaifoTheme.px(4, FaifoTheme.zoom))
            failures.push("the toggle overlaps the Agent Workspace | Connections switch")
        const previous = app.screen
        showScreen("workspace")
        sidebarOpen = false
        if (sidebar.visible || titleInset < toggleRight)
            failures.push("hiding the sidebar left it in place")
        if (workspace.headerStart < titleInset)
            failures.push("the conversation header starts under the toggle")
        sidebarOpen = true
        showScreen(previous)
        for (const failure of failures)
            console.warn("QML sidebar check failed: " + failure + " (zoom " + FaifoTheme.zoom + ")")
    }
    function brandChecks() {
        const brand = sidebar.brandLockup
        if (brand.x < 0 || brand.x + brand.width > sidebar.width || brand.height < brand.implicitHeight)
            console.warn("QML brand check failed: sidebar lockup clips")
    }
    readonly property alias teamLanguageCheckDone: teams.languageCheckDone
    readonly property alias teamLanguageProblems: teams.languageProblems
    function startTeamLanguageChecks() { showScreen("teams"); teams.startLanguageChecks() }
    function teamChecks() {
        const failures = teams.selfCheck()
        if (sidebar.dragged)
            failures.push("the dragged conversation is still held after the drop")
        const joined = teamOf("9410")
        if (!joined || joined.id !== "release")
            failures.push("the pointer drag did not add 9410 to the release team")
        for (const problem of sidebar.layoutProblems())
            failures.push("sidebar: " + problem)
        for (const failure of failures)
            console.warn("QML teams check failed: " + failure)
    }
    function teamOf(number) { return teamList.find(t => t.members.some(m => m.number === number)) || null }
    property bool compact: false
    // The sidebar shows or hides from its toggle at the top left, after the window buttons,
    // which stays in place either way (View > Hide Sidebar, ⌃⌘S).
    property bool sidebarOpen: true
    readonly property real titleBandHeight: Math.max(Mock.titleBand, FaifoTheme.px(44, FaifoTheme.zoom))
    // In full screen macOS hides the window buttons, and the toggle takes their place.
    readonly property real windowButtonsRight: visibility === Window.FullScreen ? 0 : Mock.windowButtonsRight
    // Where what sits at the top left ends when the sidebar is hidden (the window buttons and
    // the toggle): the conversation header and the band over other screens start after it.
    readonly property real titleInset: sidebar.visible ? 0
        : sidebarToggle.visible ? sidebarToggle.x + sidebarToggle.width
        : windowButtonsRight
    // Below 1600 points the sidebars give up 15% to the content; from 1600 the conversation
    // beside Editor and Git takes 20% more (WorkspaceScreen.preferredChat).
    readonly property bool wide: width >= 1600
    property size wideSize: Qt.size(1440, 900)

    function setCompact(on) {
        if (on === compact)
            return
        if (on) {
            wideSize = Qt.size(width, height)
            workspace.detailsOpen = false
            screen = "workspace"
        }
        compact = on
        width = on ? FaifoTheme.px(480, FaifoTheme.zoom) : wideSize.width
        height = on ? Math.min(height, FaifoTheme.px(760, FaifoTheme.zoom)) : wideSize.height
    }
    property var archived: [
        { number: "1022", title: "Spike the relay handshake", repository: "cinder-trail-lab", when: "Oct 28" },
        { number: "0871", title: "Old onboarding copy", repository: "cinder-trail", when: "Oct 12" }
    ]

    function setProviderIssue(provider, state) {
        const next = Object.assign({}, providerIssues)
        next[provider] = state
        providerIssues = next
        showSetup(provider)
    }

    function hideSetup(provider) {
        const next = Object.assign({}, hiddenSetups)
        next[provider] = true
        hiddenSetups = next
    }

    function showSetup(provider) {
        if (!hiddenSetups[provider])
            return
        const next = Object.assign({}, hiddenSetups)
        delete next[provider]
        hiddenSetups = next
    }

    // The guide of a provider's setup state in a dialog, from anywhere (Model & context).
    function openSetupGuide(provider) {
        const state = providerIssues[provider] || ""
        if (!Fixtures.providerSetup[state])
            return
        setupDialog.provider = provider
        setupDialog.setupId = state
        setupDialog.open()
    }

    // A provider's setup state in the Agent Workspace. One that cannot start a turn opens a new
    // conversation with that provider, its guide above the composer; one that ended a turn
    // opens a conversation whose last turn failed with it.
    function openSetup(state) {
        const setup = Fixtures.providerSetup[state]
        if (!setup)
            return
        if (!setup.transient)
            setProviderIssue(setup.provider, state)
        const number = setup.blocking ? "1204" : "7310"
        for (const r of Fixtures.repositories) {
            const base = r.conversations.find(c => c.number === number)
            if (base) {
                openConversation(r.name, Object.assign({}, base, {
                    title: setup.topic || base.title, provider: setup.name, providerId: setup.provider, model: setup.model,
                    effort: setup.provider === "cursor" ? "Default" : "Medium",
                    transcript: setup.blocking ? "welcome" : "setup", setup: state }))
                return
            }
        }
    }

    // "Use Codex instead": the new conversation's provider changes before anything was sent.
    function switchProvider(provider) {
        const entry = Fixtures.providers.find(p => p.id === provider)
        conversation = Object.assign({}, conversation, {
            provider: entry ? entry.label : provider, providerId: provider,
            model: Fixtures.providerModels[provider][0].name,
            effort: provider === "cursor" ? "Default" : "Medium" })
        notify("This conversation now uses " + (entry ? entry.label : provider))
    }

    // Model & context → Apply: the conversation's provider, model and effort.
    function chooseModel(provider, model, effort) {
        const entry = Fixtures.providers.find(p => p.id === provider)
        conversation = Object.assign({}, conversation, {
            provider: entry ? entry.label : provider, providerId: provider, model: model, effort: effort })
        notify("Applies from the next turn")
    }

    function newConversation(provider) {
        for (const r of Fixtures.repositories) {
            const base = r.conversations.find(c => c.transcript === "welcome")
            if (base) {
                openConversation(r.name, base)
                switchProvider(provider)
                return
            }
        }
    }

    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    // Schedules are a separate non-modal window; the primary navigation stays unchanged.
    property alias scheduleStore: scheduleStore
    readonly property var evidenceWindow: chromeWindow.visible ? chromeWindow : schedules.visible ? schedules : app
    ChromeWindow {
        id: chromeWindow
        window: app
    }
    function showChrome() {
        const page = flows.browser.windowPage
        if (!page) return
        chromeWindow.pageId = page.id
        chromeWindow.show()
        chromeWindow.raise()
        chromeWindow.requestActivate()
    }
    property bool scheduledTranscript: false
    property string scheduledRunId: "web"
    ScheduleStore {
        id: scheduleStore
        release: ({
            team: Fixtures.teams[0], leader: Fixtures.releaseLead,
            briefName: Fixtures.releaseBriefName, briefPrompt: Fixtures.releaseBriefPrompt
        })
    }
    SchedulesWindow {
        id: schedules; window: app; store: scheduleStore
    }
    function openSchedules(id, team) { schedules.showSchedule(id || "", team || "") }
    function editExistingSchedule(entry) { schedules.edit(entry, entry.target, entry.conversation, false) }
    function openScheduledConversation(number, scheduleId) {
        scheduledRunId = scheduleId || "web"
        const found = findConversation(number)
        if (found) openConversation(found.repository, found.conversation)
        else openConversation(Fixtures.repositories[0].name,
            Object.assign({}, Fixtures.repositories[0].conversations[0], { number: number, title: Fixtures.releaseBriefName, transcript: "short" }))
        scheduledTranscript = true
        raise(); requestActivate()
    }
    function showScheduleFailure(id, message) {
        if (schedules.visible) schedules.showFailure(id, message)
        else { scheduleToast.scheduleId = id; scheduleToast.show(message) }
    }
    function scheduleFailure() { showScheduleFailure("ci", "Schedule “Check overnight builds” failed — Codex is not signed in.") }
    function scheduleSkipped() { showScheduleFailure("retry", "Schedule “Retry the Linux build check” skipped — The conversation is busy.") }
    function scheduleChecks() {
        const found = findConversation(conversation.number)
        const entries = scheduleStore.entries
        showScreen("workspace/welcome")
        if (!workspace.scheduleChecks()) console.warn("QML schedule check: new conversation did not create its first-message schedule")
        scheduleStore.entries = entries
        if (found) openConversation(found.repository, found.conversation)
        teams.scheduleChecks()
        return schedules.checks()
    }
    function evidenceChecks() {
        let valid = true
        if (Mock.initialScreen === "schedules") valid = schedules.evidenceChecks(Mock.initialState)
        if (Mock.initialScreen === "workspace" && ["schedule-new", "schedule-repeat", "schedule-ready", "schedule-more", "schedule-at", "schedule-weekly", "schedule-existing"].includes(Mock.initialState)) valid = workspace.scheduleEvidenceChecks(Mock.initialState)
        if (Mock.initialScreen === "teams")
            valid = Mock.initialState.startsWith("planning-") ? teams.planningEvidenceChecks(Mock.initialState)
                                                            : teams.scheduleEvidenceChecks(Mock.initialState, Mock.initialPanel)
        if (Mock.initialScreen === "atlas" && app.width >= 1440 && app.height >= 900 && FaifoTheme.zoom === 1)
            valid = atlas.evidenceChecks()
        if (!valid) console.warn("QML evidence check failed: " + Mock.initialScreen + "/" + Mock.initialState + "/" + Mock.initialPanel)
        return valid
    }
    // Do not show native windows before --display has selected their monitor.
    property bool presentationReady: false
    function presentMock() { presentationReady = true; show(); schedules.present() }

    function openComposerPanel(name) {
        screen = "workspace"
        Qt.callLater(() => workspace.openComposerPanel(name))
    }

    // A worktree file opens in the current conversation's Editor view; its folder comes from
    // the explorer when not given.
    function openFile(name, path) {
        const row = Fixtures.explorer.find(r => !r.folder && r.name === name)
        setCompact(false)
        screen = "workspace"
        workspace.openFile(name, path !== undefined ? path : row ? row.path : undefined)
    }
    // The current conversation in the Editor or Git view.
    function openView(mode) {
        setCompact(false)
        screen = "workspace"
        workspace.setViewMode(mode)
    }
    function openSourceControl() { openView("git") }

    function showScreen(id) {
        schedules.hide()
        navigator.closeDialogs()
        worktrees.closeDialogs()
        sendToAgent.close()
        editor.terminal.closeCommandMenu()
        workspace.composer.closeAttachmentPreview()
        scheduledTranscript = false
        jobState = ""
        workspace.decisionFixture = ""
        if (String(id).startsWith("schedules")) {
            screen = "workspace"
            schedules.showState(String(id).split("/")[1] || "")
            return
        }
        if (["workspace/schedule-new", "workspace/schedule-repeat", "workspace/schedule-ready", "workspace/schedule-more", "workspace/schedule-at", "workspace/schedule-weekly"].includes(id)) {
            showScreen("workspace/welcome")
            Qt.callLater(() => workspace.openComposerPanel(id.split("/")[1]))
            return
        }
        if (id === "workspace/schedule-existing") {
            const found = findConversation("8116")
            openConversation(found.repository, found.conversation)
            Qt.callLater(() => workspace.openComposerPanel("schedule-existing"))
            return
        }
        if (id === "workspace/scheduled" || id === "workspace/schedule-failure") {
            openScheduledConversation("4821")
            if (id === "workspace/schedule-failure") Qt.callLater(scheduleFailure)
            return
        }
        const parts = String(id).split("/")
        const name = parts[0]
        const state = parts[1] || ""
        // A preview state starts from the Chat view; workspace/editor and workspace/git open
        // that view of a conversation.
        if (name === "workspace" && state)
            workspace.viewModes = ({})
        if (name === "workspace" && navigator.workspaceFlows.includes(state.split("-")[0])) {
            setCompact(false)
            workspace.detailsOpen = false
            navigator.showFlow(state)
            return
        }
        if (name === "workspace" && state)
            machineSample = state.startsWith("machines") ? state : ""
        if (machineSample && name === "workspace" && state) {
            setCompact(false)
            workspace.detailsOpen = false
            updateReady = false
            const key = "cinder-build/cinder-trail"
            openConversation(key, conversationsOf(key)[0])
            return
        }
        if (name === "workspace" && state === "branch-locked") {
            setCompact(false)
            workspace.detailsOpen = false
            openConversation(Fixtures.repositories[0].name, Object.assign({}, Fixtures.repositories[0].conversations[0], {
                worktree: "team/14/leader",
                branchLock: "The team leader works on team/14/leader, its own copy of integration"
            }))
            return
        }
        if (name === "attention")
            navigator.showAttention(state)
        if (name === "worktrees") {
            flows.load("resources", state)
            Qt.callLater(() => worktrees.showState(state))
        }
        if (name === "workspace" && state.startsWith("pull-requests")) {
            setCompact(false)
            const number = state === "pull-requests-empty" ? "9410"
                         : state === "pull-requests-paused" ? "8213" : "4821"
            openPullRequestConversation(number)
            if (state !== "pull-requests-test")
                workspace.openContent("pullRequests")
            if (state === "pull-requests-all")
                workspace.showAllPullRequests()
            return
        }
        if (name === "workspace" && (state === "editor" || state === "git")) {
            setCompact(false)
            const repo = Fixtures.repositories[0]
            openConversation(repo.name, repo.conversations.find(c => c.number === "4821"))
            workspace.setViewMode(state)
            return
        }
        jobState = name === "workspace" && Fixtures.jobStates[state] ? state : ""
        if (jobState) {
            setCompact(false)
            workspace.detailsOpen = false
            const found = findConversation(Fixtures.jobOwner)
            openConversation(found.repository, Object.assign({}, found.conversation, { transcript: state }))
            return
        }
        if (name === "workspace" && ["content-tabs", "content-terminal", "content-file"].includes(state)) {
            setCompact(false)
            const repo = Fixtures.repositories[0]
            openConversation(repo.name, repo.conversations.find(c => c.number === "4821"))
            workspace.openContentDemo(state.slice(8))
            return
        }
        if (name === "workspace" && state.startsWith("terminal-attachment")) {
            setCompact(false)
            workspace.detailsOpen = false
            const found = findConversation("2035")
            openConversation(found.repository, found.conversation)
            workspace.composer.setDraft("The filter broke the build. Can you fix it?")
            attachTerminalText(found.repository, found.conversation)
            if (state.endsWith("-preview"))
                Qt.callLater(() => workspace.composer.previewAttachment(0))
            return
        }
        if (name === "workspace" && state.startsWith("plan-")) {
            setCompact(false)
            const repo = Fixtures.repositories[0]
            openConversation(repo.name, repo.conversations.find(c => c.number === "4821"))
            workspace.openPlan(state.slice(5))
            return
        }
        if (name === "workspace" && teamTranscripts[state]) {
            setCompact(false)
            workspace.detailsOpen = false
            const repo = Fixtures.repositories[0]
            const member = repo.conversations.find(c => c.number === teamTranscripts[state])
            openConversation(repo.name, Object.assign({}, member, { transcript: state }))
            return
        }
        installState = ""
        if ((name === "workspace" || name === "settings") && state.startsWith("install-")) {
            setCompact(false)
            installState = state.slice(8)
            installAgent = installState === "newer" || installState === "outdated" ? "codex" : "claude"
            if (name === "settings") {
                settingsTab = "providers"
                screen = "settings"
            } else {
                workspace.detailsOpen = false
                for (const r of Fixtures.repositories) {
                    const base = r.conversations.find(c => c.number === "1204")
                    if (base) {
                        const entry = Fixtures.providers.find(p => p.id === installAgent)
                        openConversation(r.name, Object.assign({}, base, {
                            transcript: "welcome", provider: entry ? entry.label : Installs.agents[installAgent].name,
                            providerId: installAgent, model: Fixtures.providerModels[installAgent][0].name }))
                        break
                    }
                }
            }
            return
        }
        if (name === "workspace" && state.startsWith("setup-")) {
            setCompact(false)
            workspace.detailsOpen = false
            openSetup(state.slice(6))
            return
        }
        if (id === "settings/providers-setup") {
            // Settings → Providers with two providers to fix.
            setProviderIssue("cursor", "cli-missing")
            setProviderIssue("claude", "expired")
            settingsTab = "providers"
            screen = "settings"
            return
        }
        if (state === "compact") {
            setCompact(true)
            return
        }
        setCompact(false)
        if (state === "storage-warning" || id === "settings/storage")
            storageWarning = true
        if (name === "workspace") {
            workspace.decisionFixture = state.startsWith("decision-") ? state.slice(9) : ""
            const kind = workspace.decisionFixture !== "" ? "decision" : state === "details" ? "activity" : state === "report-details" ? "report" : state
            if (kind) {
                for (const r of Fixtures.repositories) {
                    const match = r.conversations.find(c => c.transcript === kind)
                    if (match) {
                        openConversation(r.name, match)
                        break
                    }
                }
            }
            workspace.detailsOpen = state === "details" || state === "report-details"
            if (state === "details") workspace.openContent("changes")
            if (state === "report-details") workspace.openContent("report")
        }
        if (name === "settings") {
            if (state.startsWith("browser-window-")) {
                chromeWindowEnabled = state !== "browser-window-off"
                chromeWindowUnavailable = state === "browser-window-unavailable"
                settingsTab = "browser"
            } else {
                settingsTab = state || "appearance"
            }
        }
        if (name === "connections") {
            remoteActivity = !["no-activity", "machines"].includes(state)
            connections.machinesOnly = state === "machines"
            connections.devicesOnly = state === "devices"
            signedIn = !["signed-out", "expired", "sign-in"].includes(state)
            signInExpired = state === "expired"
            if (state === "sign-in")
                Qt.callLater(connections.openSignIn)
        }
        if (name === "teams" && state) {
            teams.pullRequestsOpen = false
            teams.showState(state)
            if (state === "pull-requests")
                teams.openPullRequests()
        }
        if (name === "atlas")
            atlas.selectFlow(state === "sync" ? 1 : 0)
        if (name === "editor") {
            const sending = state.startsWith("send-")
            editorTerminal = state === "terminal" || sending
            editor.terminal.sample = sending ? TerminalSamples.failedBuild : null
            if (state === "send-menu")
                Qt.callLater(() => editor.terminal.openCommandMenu(editor.terminal.px(330), editor.terminal.px(-150)))
            else if (sending)
                Qt.callLater(() => openSendToAgent(state === "send-empty"))
            editorFile = state.startsWith("markdown") ? "release-checklist.md"
                       : state === "samples" ? "design-system.md" : ""
            editorSource = state === "markdown-source"
        }
        screen = name
    }

    function repositoryOf(number) {
        const found = findConversation(number)
        return found ? found.repository : ""
    }
    // Terminal text goes beside what the conversation's composer holds; the user presses Send.
    function openSendToAgent(noConversations) {
        sendToAgent.noConversations = noConversations === true
        sendToAgent.open()
    }
    function attachTerminalText(repositoryName, item) {
        openConversation(repositoryName, item)
        workspace.composer.attachTerminalText(item.number, TerminalSamples.card)
    }

    function openConversation(repositoryName, item) {
        repository = repositoryName
        conversation = item
        flows.attention.viewConversation(repositoryName, item.number)
        screen = "workspace"
    }

    function openPullRequestConversation(number) {
        const found = findConversation(number)
        openConversation(found.repository, found.conversation)
    }

    function openEveryOverlay() {
        spotlight.open()
        spotlight.close()
        picker.open()
        picker.close()
        renameDialog.open()
        renameDialog.close()
        setupDialog.setupId = "cli-missing"
        setupDialog.open()
        setupDialog.close()
        deleteDialog.open()
        deleteDialog.close()
        connections.openActivity("iPhone 16")
        connections.closeActivity()
        teams.openEveryOverlay()
        toast.show("Smoke test")
    }

    function notify(message) { toast.show(message) }

    // The image viewer over the whole window, as the app opens a capture or an image file.
    function openImages(images, index) {
        imageViewer.items = images
        imageViewer.openAt(index)
    }

    // Settings › Agent models opens the model picker in the Agent Workspace, as the app does.
    function openAgentModels() {
        showScreen("workspace")
        Qt.callLater(() => workspace.openComposerPanel("model"))
    }

    // No title bar on macOS: the sidebar's top band holds the window buttons (Mock.titleBand).
    flags: Mock.windowFlags
    // ApplicationWindow pads its content by the safe area, which is the title bar here; the
    // content runs under the window buttons instead. Without the band (offscreen, other
    // platforms) the padding is left alone: its default also keeps the content below a menu
    // bar drawn in the window, which a binding cannot restore.
    Component.onCompleted: {
        if (Mock.titleBand > 0) {
            topPadding = 0
            leftPadding = 0
            rightPadding = 0
            bottomPadding = 0
        }
    }
    width: 1440
    height: 900
    minimumWidth: compact ? 360 : 1024
    minimumHeight: 640
    visible: false
    title: "FaifoCode Pro · Mock"
    color: FaifoTheme.t.pageBg
    font.family: FaifoTheme.fontFamily

    function initializeMock() {
        showScreen(Mock.initialScreen + (Mock.initialState ? "/" + Mock.initialState : ""))
        if (Mock.initialPanel === "images")
            Qt.callLater(() => openImages(Fixtures.captures, 1))
        else if (Mock.initialPanel === "picker")
            Qt.callLater(() => picker.open())
        else if (Mock.initialPanel === "setup")
            Qt.callLater(() => openSetupGuide(conversation.providerId || "claude"))
        else if (["activity", "device", "device-focus"].includes(Mock.initialPanel) && screen === "connections") {
            Qt.callLater(() => connections.openActivity(Mock.initialPanel === "activity" ? "" : "iPhone 16"))
            if (Mock.initialPanel === "device-focus")
                Qt.callLater(() => Qt.callLater(() => connections.focusActivityRow(3)))
        }
        else if (Mock.initialPanel === "view-menu")
            Qt.callLater(() => viewMenu.open())
        else if (Mock.initialPanel === "schedule-editor")
            Qt.callLater(() => schedules.showState("edit"))
        else if (Mock.initialPanel === "sidebar-hidden")
            sidebarOpen = false
        else if (Mock.initialPanel === "rename")
            Qt.callLater(() => renameDialog.open())
        else if (Mock.initialPanel === "delete")
            Qt.callLater(() => deleteDialog.open())
        else if (Mock.initialPanel === "toast")
            // The app-wide toast, for the side by side with the app.
            Qt.callLater(() => notify("Saved the plan"))
        else if (["repo-menu", "team-menu", "row-menu", "drag-member", "repo-folded"].includes(Mock.initialPanel))
            Qt.callLater(() => sidebar.openMenu(Mock.initialPanel))
        else if (screen === "teams" && Mock.initialPanel)
            Qt.callLater(() => teams.openDialog(Mock.initialPanel))
        else if (["pair", "linux", "linux-hostkey", "linux-relay", "linux-details", "signin"].includes(Mock.initialPanel) && screen === "connections")
            Qt.callLater(() => connections.openDialog(Mock.initialPanel))
        else if (Mock.initialPanel === "job" && jobState)
            Qt.callLater(showJob)
        else if (Mock.initialPanel && screen === "workspace")
            Qt.callLater(() => workspace.openComposerPanel(Mock.initialPanel))
    }

    Shortcut {
        sequences: ["Ctrl+K", "Meta+K"]
        onActivated: spotlight.open()
    }
    Shortcut {
        sequences: ["Ctrl+Shift+M", "Meta+Shift+M"]
        onActivated: app.setCompact(!app.compact)
    }
    Shortcut {
        // ⌃⌘S on macOS, as the system's sidebar apps.
        sequences: ["Ctrl+Meta+S"]
        enabled: sidebarToggle.visible
        onActivated: app.sidebarOpen = !app.sidebarOpen
    }
    Shortcut {
        sequence: "Ctrl+,"
        onActivated: app.showScreen("settings")
    }

    menuBar: Basic.MenuBar {
        visible: !Mock.drawsMacWindow
        FaifoMenu { title: "File"; FaifoMenuItem { text: "New Conversation"; onTriggered: app.showScreen("workspace/welcome") } }
        FaifoMenu { title: "Edit"; FaifoMenuItem { text: "Settings…"; onTriggered: app.showScreen("settings") } }
        FaifoMenu { title: "Go"; FaifoMenuItem { text: "Quick Open…"; onTriggered: spotlight.open() } }
        FaifoMenu { title: "Git"; FaifoMenuItem { text: "Source Control"; onTriggered: app.openSourceControl() } }
        FaifoMenu {
            id: viewMenu
            title: "View"
            FaifoMenuItem {
                text: app.sidebarOpen ? "Hide Sidebar" : "Show Sidebar"
                shortcut: "⌃⌘S"
                iconName: "panel-left"
                enabled: sidebarToggle.visible
                onTriggered: app.sidebarOpen = !app.sidebarOpen
            }
            FaifoMenuSeparator {}
            FaifoMenuItem { text: "Agent Workspace"; onTriggered: app.showScreen("workspace") }
            // The conversation's views; Files & Editor and Source Control are gone from the sidebar.
            FaifoMenuItem { text: "Git View"; onTriggered: app.openView("git") }
            FaifoMenuItem { text: "Editor View"; onTriggered: app.openView("editor") }
            FaifoMenuItem { text: "Chat View"; onTriggered: app.openView("chat") }
            FaifoMenuItem { text: "Connections"; onTriggered: app.showScreen("connections") }
            FaifoMenuItem { text: "Attention"; iconName: "view-list"; onTriggered: navigator.openInbox("", "") }
            FaifoMenuItem { text: "Worktrees"; iconName: "folder"; onTriggered: navigator.openWorktrees("") }
            FaifoMenuSeparator {}
            FaifoMenuItem { text: "Schedules…"; shortcut: "⇧⌘J"; iconName: "clock"; onTriggered: app.openSchedules() }
        }
    }
    Shortcut { sequences: ["Ctrl+Shift+J", "Meta+Shift+J"]; onActivated: app.openSchedules() }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Sidebar {
            id: sidebar
            Layout.fillHeight: true
            // 283 less 15%; below the 1600 breakpoint, 15% less again (204). Never so narrow
            // that its switch runs under the toggle.
            Layout.preferredWidth: Math.max(FaifoTheme.px(app.wide ? 240 : 204, FaifoTheme.zoom),
                                            sidebar.bandWidthAfter(sidebarToggle.x + sidebarToggle.width))
            visible: app.sidebarOpen && app.screen !== "mobile-picker" && !app.compact
            window: app
        }

        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: 1
            visible: sidebar.visible
            color: FaifoTheme.t.sidebarBorder
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // With the sidebar hidden, a band over the screens other than the conversation (whose
            // header is the title bar) keeps their tops clear of the window buttons and toggle.
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: app.titleBandHeight
                visible: !sidebar.visible && sidebarToggle.visible && app.screen !== "workspace"
                color: FaifoTheme.t.pageBg

                TitleBarArea { anchors.fill: parent }

                Rectangle {
                    anchors.bottom: parent.bottom
                    width: parent.width
                    height: 1
                    color: FaifoTheme.t.panelBorder
                }
            }

            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: ["workspace", "editor", "changes", "connections", "settings",
                               "atlas", "mobile-picker", "teams", "brand", "attention", "worktrees"].indexOf(app.screen)

                WorkspaceScreen { id: workspace; window: app; toastCoordinateSpace: toast.parent }
                EditorScreen { id: editor; window: app }
                SourceControlScreen { window: app }
                ConnectionsScreen { id: connections; window: app }
                SettingsScreen { window: app }
                AtlasBuilderScreen { id: atlas; window: app }
                MobilePickerScreen { window: app }
                TeamsScreen { id: teams; window: app }
                BrandScreen { }
                AttentionScreen { window: app }
                WorktreesScreen { id: worktrees; window: app }
            }
        }
    }

    // The macOS window buttons of an offscreen picture, where placeMacWindowButtons puts the real ones.
    Row {
        x: 20
        y: Math.round((Mock.titleBand - height) / 2)
        spacing: 8
        visible: Mock.drawsMacWindow && !Mock.productShot
        Repeater {
            model: ["#ff5f57", "#febc2e", "#28c840"]
            Rectangle {
                required property color modelData
                width: 14
                height: 14
                radius: 7
                color: modelData
            }
        }
    }

    // The sidebar toggle, after the window buttons in the top band (Mock.titleBand), or at the
    // top left without them (and in full screen, which hides them). It stays put when the sidebar hides, as the system's sidebar
    // apps keep theirs.
    FaifoIconButton {
        id: sidebarToggle
        objectName: "sidebarToggle"
        x: app.windowButtonsRight > 0 ? app.windowButtonsRight + FaifoTheme.px(10, FaifoTheme.zoom)
                                       : FaifoTheme.px(8, FaifoTheme.zoom)
        y: Math.round((app.titleBandHeight - height) / 2)
        visible: app.screen !== "mobile-picker" && !app.compact
        iconName: "panel-left"
        text: app.sidebarOpen ? "Hide sidebar" : "Show sidebar"
        onClicked: app.sidebarOpen = !app.sidebarOpen
    }

    FaifoCommandPalette {
        id: spotlight
        groups: {
            const query = spotlight.query.toLowerCase()
            if (!query)
                return Fixtures.spotlightGroups
            return Fixtures.spotlightGroups.map(group => ({
                title: group.title,
                items: group.items.filter(item => (item.title + " " + item.detail)
                                                      .toLowerCase().includes(query))
            }))
        }
        placeholderText: "Search files, conversations, Atlases and commands"
        onActivated: item => {
            if (item.id.startsWith("file:")) {
                app.openFile(item.title)
                return
            }
            if (item.id.startsWith("flow:")) {
                navigator.openCommand(item.id.slice(5))
                return
            }
            app.showScreen(item.screen)
            if (item.id.startsWith("chat:"))
                navigator.openAgent(item.id.slice(5))
        }
    }

    RepositoryPicker {
        id: picker
        window: app
    }

    // A provider's setup guide (Model & context → Show setup steps). It closes once the
    // provider is fixed.
    FaifoDialog {
        id: setupDialog
        property string provider
        property string setupId
        readonly property var setup: Fixtures.providerSetup[setupId] || ({})
        readonly property bool resolved: provider !== "" && !app.providerIssues[provider]
        onResolvedChanged: if (resolved && visible) close()
        title: setup.title || ""
        ProviderSetupCard {
            Layout.fillWidth: true
            setupId: setupDialog.setupId
            window: app
            inDialog: true
        }
        actions: [
            FaifoButton { text: "Close"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: setupDialog.reject() }
        ]
    }

    // Worktrees are made where a conversation needs one: Repository & worktree → Create
    // worktree, a repository's menu or the New conversation card.
    SendToAgentPalette { id: sendToAgent; window: app }
    WorkflowDialogs { id: workflowDialogs; window: app; anchors.fill: parent }

    FaifoDialog {
        id: renameDialog
        title: "Rename conversation"
        FaifoFieldRow {
            width: parent.width
            label: "Name"
            FaifoTextField {
                id: renameField
                width: parent.width
                text: app.conversation.title
            }
        }
        actions: [
            FaifoButton { text: "Cancel"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: renameDialog.reject() },
            FaifoButton {
                text: "Rename"
                variant: FaifoTheme.ButtonVariant.Primary
                onClicked: {
                    renameDialog.accept()
                    app.notify("Renamed to “" + renameField.text + "”")
                }
            }
        ]
    }

    FaifoDialog {
        id: deleteDialog
        title: "Delete conversation?"
        Text {
            width: parent.width
            wrapMode: Text.Wrap
            text: "@agent/" + app.conversation.number + " and its transcript are removed from this "
                  + "Mac. Its worktree and files stay. Archive keeps a conversation you may need again."
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.px(FaifoTheme.t.textMd, FaifoTheme.zoom)
            lineHeight: 1.4
        }
        actions: [
            FaifoButton { text: "Cancel"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: deleteDialog.reject() },
            FaifoButton { text: "Archive instead"; onClicked: { deleteDialog.reject(); app.notify("Conversation archived") } },
            FaifoButton {
                text: "Delete"
                variant: FaifoTheme.ButtonVariant.Danger
                onClicked: { deleteDialog.accept(); app.notify("Conversation deleted") }
            }
        ]
    }

    property alias renameDialog: renameDialog
    property alias deleteDialog: deleteDialog
    property alias dialogs: workflowDialogs
    property alias spotlight: spotlight
    property alias picker: picker

    FaifoLightbox {
        id: imageViewer
        tools: FaifoTheme.LightboxTool.ZoomOut | FaifoTheme.LightboxTool.ZoomLevel
               | FaifoTheme.LightboxTool.ZoomIn | FaifoTheme.LightboxTool.Rotate
               | FaifoTheme.LightboxTool.Copy | FaifoTheme.LightboxTool.Download
               | FaifoTheme.LightboxTool.Print | FaifoTheme.LightboxTool.Fullscreen
        onToolTriggered: tool => {
            if (tool === FaifoTheme.LightboxTool.Copy)
                app.notify("Copied the image")
            else if (tool === FaifoTheme.LightboxTool.Download)
                app.notify("Saved " + (item ? item.caption.split(" · ").pop() : "the image")
                           + " to Downloads")
            else if (tool === FaifoTheme.LightboxTool.Print && item)
                Mock.printImage(item.source, rotationAngle, item.caption)
            else if (tool === FaifoTheme.LightboxTool.Fullscreen)
                app.visibility = app.visibility === Window.FullScreen ? Window.Windowed
                                                                      : Window.FullScreen
        }
    }

    ScheduleFailureToast {
        id: scheduleToast
        bottomAvoidance: app.screen === "workspace" ? workspace.toastBottomAvoidance : 0
        onOpenRequested: id => app.openSchedules(id)
    }
    FaifoToast {
        id: toast
        bottomAvoidance: app.screen === "workspace" ? workspace.toastBottomAvoidance : 0
    }
}
