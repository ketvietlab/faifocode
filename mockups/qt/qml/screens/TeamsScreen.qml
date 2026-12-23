// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import FaifoCodeMock.Native
import "../schedules/ScheduleSamples.js" as ScheduleSamples
import "../parts/TeamLanguageChecks.js" as TeamLanguageChecks
import "../parts/EpicSamples.js" as EpicSamples
import "../parts/TeamPlanning.js" as Planning
import "../parts/TeamContext.js" as Context

// Teams (concept): several conversations with one goal. The page answers, in order, what waits
// for the user, who is on the team and what each member holds, and where every task stands.
// A leader (who also writes the requirements) assigns tasks; a developer owns a lane of the
// code; a reviewer checks the lanes it is given. Every change here is local to the mock.
Item {
    id: screen
    objectName: "teamsScreen"

    required property var window
    property var teams: Fixtures.teams.concat([ScheduleSamples.waitingTeam(Fixtures.teams[0])])
    property int teamIndex: 0
    readonly property var team: teams[teamIndex] || null
    property bool pullRequestsOpen: false
    readonly property string pullRequestTeamId: team ? team.id : ""
    property var pullRequestSession: null
    ContentTabsStore { id: pullRequestTabs }
    function syncPullRequestSession() {
        pullRequestSession = pullRequestTeamId ? pullRequestTabs.get(pullRequestTeamId) : null
        if (pullRequestsOpen && pullRequestSession && teamDetails)
            teamDetails.openContent("pullRequests")
    }
    onPullRequestTeamIdChanged: syncPullRequestSession()
    Component.onCompleted: syncPullRequestSession()
    function openPullRequests() {
        teamDetails.openContent("pullRequests")
        pullRequestsOpen = true
    }
    readonly property var planningDocuments: Planning.documents(teams)
    property int nextPlanningPullRequest: 300
    // The Tasks filter: a task state, or "" for every task.
    property string filter: ""
    property var openTask: null
    property var handover: null

    readonly property var states: ({
        todo: { label: copy("To do"), tone: FaifoTheme.BadgeTone.Neutral },
        doing: { label: copy("In progress"), tone: FaifoTheme.BadgeTone.Accent },
        review: { label: copy("In review"), tone: FaifoTheme.BadgeTone.Info },
        // Passed review with every criterion met; waits for whoever merges (#463).
        ready: { label: copy("Ready to merge"), tone: FaifoTheme.BadgeTone.Success },
        blocked: { label: copy("Blocked"), tone: FaifoTheme.BadgeTone.Warning },
        done: { label: copy("Done"), tone: FaifoTheme.BadgeTone.Success }
    })
    readonly property var filters: ["", "doing", "review", "ready", "blocked", "done"]
    readonly property var roles: ({
        leader: { label: copy("Leader · Requirements"), tone: FaifoTheme.BadgeTone.Accent },
        developer: { label: copy("Developer"), tone: FaifoTheme.BadgeTone.Neutral },
        reviewer: { label: copy("Reviewer"), tone: FaifoTheme.BadgeTone.Info }
    })
    readonly property var memberStates: ({
        working: { label: copy("Working"), color: FaifoTheme.t.accentText },
        waiting: { label: copy("Waiting for review"), color: FaifoTheme.t.textSecondary },
        blocked: { label: copy("Blocked"), color: FaifoTheme.t.warning },
        idle: { label: copy("Idle"), color: FaifoTheme.t.textMuted }
    })

    property bool compactBoard: false
    readonly property bool releaseBoard: compactBoard && !!team && team.id === Fixtures.teams[0].id
    readonly property var members: team ? team.members : []
    // T-56 (ADR 0125): a team works in English or Vietnamese; a team without one is English.
    readonly property var languages: [{ code: "en", name: "English" }, { code: "vi", name: "Tiếng Việt" }]
    readonly property string teamLanguage: team && team.language ? team.language : "en"
    readonly property var tasks: team ? team.tasks : []
    // T-37 (ADR 0114 §10): the disk that holds the team's worktrees, as the daemon measures it.
    // Below Fixtures.diskWarnGb it warns, below Fixtures.diskStopGb builds should stop; nothing
    // is paused or removed for the user.
    readonly property var storage: team && team.storage ? team.storage : null
    readonly property string diskLevel: !storage ? ""
        : storage.free < Fixtures.diskStopGb ? "stop" : storage.free < Fixtures.diskWarnGb ? "low" : ""
    readonly property var doneWorktrees: storage ? storage.worktrees : []
    // T-62: "Remove all…" is running, and what its last run did: { removed: [ids], kept: {id: reason} }.
    property bool removingAll: false
    property var removalOutcome: null
    function gb(value) { return value.toFixed(1) + " GB" }
    readonly property var scheduledUpdates: !releaseBoard && team && window.scheduleStore.find("web")
        && window.scheduleStore.find("web").teamId === team.id
        ? [{ icon: "clock", text: copy("Scheduled run: %1 → leader").arg(Fixtures.releaseBriefName), detail: copy("Schedule · @agent/%1").arg(Fixtures.releaseLead.number), when: "08:00" }] : []
    readonly property var decisions: team ? team.decisions : []
    readonly property var shownTasks: filter === "" ? tasks : tasks.filter(t => t.state === filter)
    readonly property var leader: members.find(m => m.role === "leader") || null
    readonly property int developers: members.filter(m => m.role === "developer").length
    readonly property int reviewers: members.filter(m => m.role === "reviewer").length
    // Epics carry steps: the board then counts steps instead of criteria.
    readonly property bool epicBoard: tasks.some(t => (t.steps || []).length > 0)
    readonly property int doneTasks: tasks.filter(t => t.state === "done").length
    // Past three developers one reviewer's reviews queue; a second reviewer shortens it (T-23).
    readonly property bool reviewQueue: developers >= 4 && reviewers === 1
    // A team has one to Fixtures.mostDevelopers developers.
    readonly property bool full: developers >= Fixtures.mostDevelopers
    // New teams count on from here, so a deleted team's id is never given again.
    property int teamsCreated: 0
    // Hides the secondary columns when the page is narrow.
    readonly property bool wide: content.width >= px(860)

    function copy(source) { return Mock.teamText(screen.teamLanguage, source) }
    property bool languageCheckDone: true
    property var languageProblems: []
    function startLanguageChecks() {
        languageCheckDone = false
        TeamLanguageChecks.run(screen, problems => {
            languageProblems = problems
            languageCheckDone = true
        })
    }

    function whenText(value) {
        if (value === "Just now") return copy("Just now")
        if (value.indexOf("Today, ") === 0) return copy("Today, %1").arg(value.slice(7))
        let match = /^(\d+) min ago$/.exec(value)
        if (match) return copy("%1 min ago").arg(match[1])
        match = /^(\d+) hours? ago$/.exec(value)
        if (match) return (Number(match[1]) === 1 ? copy("%1 hour ago") : copy("%1 hours ago")).arg(match[1])
        return value
    }

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function reference(number) { return number ? "@agent/" + number : copy("Unassigned") }
    function member(number) { return members.find(m => m.number === number) || null }
    function count(n, one, many) { return n + " " + copy(n === 1 ? one : many) }
    // T-23: what a reviewer reviews now and what waits for it.
    function reviewingText(reviewer) {
        return reviewer.reviewing ? copy("Reviewing %1").arg(reviewer.reviewing)
             : (reviewer.reviews || []).length > 0 ? copy("Reviews %1").arg(reviewer.reviews.join(", ")) : copy("Reviews every lane")
    }
    function queueText(reviewer) {
        const queue = reviewer.queue || []
        return queue.length === 0 ? copy("Nothing queued") : copy("Queued: %1").arg(queue.join(", "))
    }

    // Replaces the current team with a changed copy, so every binding follows.
    function change(patch) {
        const next = teams.slice()
        next[teamIndex] = Object.assign({}, team, patch)
        teams = next
    }
    function reopenPlanning() {
        if (!team || team.planning) return
        const history = team.mergedPlans || []
        change({ planning: Planning.reopen(team.id, history[history.length - 1], tasks, ++nextPlanningPullRequest), planningDemo: true })
    }
    function planningAction(action) {
        const round = team.planning
        if (action === "publish") {
            const published = Planning.publish(round, tasks)
            if (published) change({ planning: null, mergedPlans: (team.mergedPlans || []).concat([round]), tasks: published })
        } else {
            change({ planning: Planning.act(round, action) })
        }
    }
    function changeTask(id, patch, event) {
        change({ tasks: tasks.map(t => t.id !== id ? t : Object.assign({}, t, patch, {
            history: event ? t.history.concat([{ when: "Just now", text: event }]) : t.history })) })
        if (openTask && openTask.id === id)
            openTask = tasks.find(t => t.id === id)
    }

    // `teams/empty`: no team yet. `teams/large`: a fourth developer, so reviews queue;
    // `teams/two-reviewers`: the same team with a second reviewer, and no queue notice.
    // `teams/ready`: the user merges, and T-1 passed review: "Merge T-1?" waits for the user.
    // `teams/paused`: the team used its automatic turns and waits for the user to go on.
    function showState(state) {
        const vietnamese = state === "vi" || state.indexOf("vi-") === 0
        if (vietnamese) state = state === "vi" ? "" : state.slice(3)
        teams = state === "empty" ? [] : Fixtures.teams.concat([ScheduleSamples.waitingTeam(Fixtures.teams[0])])
        // `teams/live`: content as a team writes it: long choices, descriptions, lanes, updates.
        if (state === "live")
            teams = [Fixtures.liveTeam]
        teamIndex = 0
        compactBoard = state === "board"
        if (releaseBoard)
            change({
                tasks: tasks.filter(task => ["T-1", "T-5"].includes(task.id)),
                decisions: decisions.slice(0, 1),
                updates: team.updates.slice(0, 1),
                storage: { free: storage.free, worktrees: [] }
            })
        if (vietnamese) change({ language: "vi" })
        filter = ""
        if (state.startsWith("planning-") && !state.startsWith("planning-create")) {
            change({ id: "onboarding-planning", branch: "integration",
                name: state === "planning-missing-reference"
                    ? "Customer onboarding and workspace discovery across the cross-functional enablement program"
                    : "Customer onboarding",
                goal: "Make the first workspace easier to find without changing existing customer data.",
                planningDemo: true, automaticTurns: 0, tasks: [], decisions: [], updates: [],
                storage: null })
        }
        if (state === "planning-active" || state === "planning-reopened" || state === "planning-impact") {
            const prior = Planning.fixture("merged")
            const running = Object.assign(Planning.task("T-1", prior), { state: "doing", owner: members.find(m => m.role === "developer").number })
            const queued = Object.assign(Planning.task("T-2", prior), { title: "Review the onboarding checklist" })
            change({ mergedPlans: [prior], tasks: [running, queued] })
            if (state !== "planning-active") reopenPlanning()
            if (state === "planning-impact") {
                const next = Planning.draft(team.planning, Planning.suggestedMarkdown() + "\n- Replace the current workspace entry route.")
                change({ planning: Planning.act(next, "submit") })
            }
        } else if (state.startsWith("planning-") && !state.startsWith("planning-create")) {
            change({ planning: Planning.fixture(state.slice(9)) })
        }
        if (state === "planning-create" || state === "planning-create-off")
            Qt.callLater(() => screen.openDialog(state))
        if (state === "scheduled") {
            teamIndex = teams.findIndex(t => t.id === "website")
        }
        if (state === "large" || state === "two-reviewers")
            change({ members: members.concat([{ number: "9079", title: "Check this worktree", role: "developer",
                provider: "Claude · Opus 5.5", lane: "Onboarding",
                state: "idle", now: copy("No task yet") }]) })
        // `teams/two-reviewers` (T-23): the large team with a second reviewer; each reviews one
        // task of its own, so T-1 and T-6 are reviewed at the same time.
        if (state === "two-reviewers")
            change({ tasks: tasks.map(t => t.id === "T-1" ? Object.assign({}, t, { state: "review" }) : t),
                members: members.map(m => m.role !== "reviewer" ? m
                    : Object.assign({}, m, { reviewing: "T-1", queue: [] }))
                .concat([{ number: "4590", title: "Reviewer 2", role: "reviewer", provider: "Claude · Opus 5.5",
                    lane: "", reviews: [], state: "working", now: "Reviewing T-6",
                    reviewing: "T-6", queue: [] }]) })
        if (state === "task")
            Qt.callLater(() => screen.showTask("T-3"))
        // `teams/epics`: the same work as three epics with steps; `teams/epic` opens E-1, and
        // `teams/epic-split` opens E-3, the epic kept apart with a reason.
        if (state === "epics" || state === "epic" || state === "epic-split")
            change({ tasks: EpicSamples.tasks, updates: EpicSamples.updates,
                decisions: decisions.map(d => Object.assign({}, d, { task: d.task === "T-5" ? "E-2" : "E-3" })),
                members: members.map(m => Object.assign({}, m, { now: EpicSamples.memberNow[m.number] || m.now })) })
        if (state === "epic" || state === "epic-split")
            Qt.callLater(() => screen.showTask(state === "epic" ? "E-1" : "E-3"))
        // `teams/goal-open`: the team's goal opened with Show more.
        if (state === "goal-open")
            Qt.callLater(() => { teamGoalText.expanded = true })
        if (state === "live-task")
            Qt.callLater(() => { screen.showState("live"); screen.showTask("T-1") })
        if (state === "ready")
            change({ merges: "user",
                tasks: tasks.map(t => t.id !== "T-1" ? t : Object.assign({}, t, { state: "ready",
                    history: t.history.concat([
                        { when: "Today, 12:20", text: copy("@agent/4583 passed round 1 of 3 with no findings") },
                        { when: "Today, 12:20", text: copy("Every criterion is met: Ready to merge") }]) })),
                decisions: [mergeDecision].concat(decisions) })
        // `teams/disk-low` and `teams/disk-stop` (T-37): the two levels of the disk warning.
        if (state === "disk-low" || state === "disk-stop")
            change({ storage: Object.assign({}, storage, { free: state === "disk-low" ? 18.4 : 9.6 }) })
        if (state === "paused")
            change({ paused: true, pausedReason: "budget", automaticTurns: turnBudget,
                decisions: [makeBudgetDecision(vietnamese ? "vi" : "en", turnBudget)].concat(decisions),
                members: members.map(m => m.state === "working"
                    ? Object.assign({}, m, { state: "idle", now: copy("Waits: the team is paused") }) : m) })
    }
    // What the daemon raises itself (#463, #459): a merge under the user setting, and the budget.
    readonly property var mergeDecision: ({ id: "D-3", kind: "merge", question: copy("Merge T-1 into release/1.4?"),
        detail: copy("The review passed with no findings and every criterion is met. You chose to merge each task yourself."),
        askedBy: "", task: "T-1", when: "Just now", options: ["Merge", copy("Not yet")], recommended: 0 })
    // The daemon words it with the team's own budget (ADR 0114, open point 2).
    readonly property int turnBudget: team && team.turnBudget ? team.turnBudget : Fixtures.turnBudget
    readonly property int automaticTurns: team && team.automaticTurns ? team.automaticTurns : 0
    readonly property var budgetDecision: makeBudgetDecision(screen.teamLanguage, turnBudget)
    function makeBudgetDecision(language, budget) {
        const copy = source => Mock.teamText(language, source)
        return ({ id: "D-4", kind: "budget",
        question: copy("The team used its %1 automatic turns. Continue?").arg(budget),
        detail: copy("No member starts a turn on its own until you answer. Messages wait and arrive in order."),
        askedBy: "", task: "", when: "Just now", options: [copy("Continue (%1 more turns)").arg(budget), copy("Stop")], recommended: 0 })
    }
    // T-40: how the team reviews. The review passes per PR are one to five (two by default),
    // counting every reviewer's pass; the place is the board or the task's pull request. A
    // change applies from the next review request: a task already past a lowered limit is
    // blocked for the leader then, not at once.
    readonly property int reviewRounds: team && team.reviewRounds ? team.reviewRounds : 2
    readonly property string reviewPlace: team && team.reviewPlace ? team.reviewPlace : "board"
    // Fixes of p2 and nit findings skip another pass; on unless the team turned it off.
    readonly property bool developerFixesMinor: !team || team.developerFixesMinor !== false
    function reviewText(rounds, place) {
        return (rounds === 1 ? copy("1 review pass") : copy("%1 review passes").arg(rounds))
            + (place === "pull_request" ? copy(" on the pull request") : copy(" on the board"))
    }
    function changeReview(rounds, place, fixesMinor) {
        const minorChanged = fixesMinor !== undefined && fixesMinor !== developerFixesMinor
        const reviewChanged = rounds !== reviewRounds || place !== reviewPlace
        if (!reviewChanged && !minorChanged)
            return
        const updates = []
        if (reviewChanged)
            updates.push({ icon: "eye", text: copy("Max review passes: ") + rounds
                            + (place === "pull_request" ? copy(", on the pull request") : copy(", on the board"))
                            + copy(", from the next review request"),
                        detail: copy("You · the team"), when: "Just now" })
        if (minorChanged)
            updates.push({ icon: "eye", text: fixesMinor
                            ? copy("A developer fixes p2 findings and verifies them without another review pass.")
                            : copy("Every fix of review findings goes through another review pass."),
                        detail: copy("You · the team"), when: "Just now" })
        change({ reviewRounds: rounds, reviewPlace: place,
            developerFixesMinor: minorChanged ? fixesMinor : developerFixesMinor,
            updates: updates.concat(team.updates) })
        window.notify(team.name + ": " + reviewText(rounds, place).toLowerCase())
    }
    // When members compact or start a new context (parts/TeamContext.js). A save takes a moment and
    // may fail: `contextSaveOutcome` is "" (saved), "fail" (the next save only) or "hold" (never ends).
    readonly property var contextLimits: team && team.contextLimits ? team.contextLimits : Context.defaults()
    property var contextSave: null
    property string contextSaveOutcome: ""
    function saveContext(limits) {
        contextSave = { team: team.id, limits: limits }
        if (contextSaveOutcome !== "hold")
            contextSaving.restart()
    }
    function finishContextSave() {
        const save = contextSave
        const failed = contextSaveOutcome === "fail"
        contextSave = null
        contextSaveOutcome = ""
        const target = teams.find(t => t.id === save.team)
        if (!target)
            return
        const showing = contextDialog.visible && team && team.id === save.team
        if (failed) {
            if (showing)
                contextDialog.failure = copy("FaifoEngine did not answer. Your changes are still here; save again.")
            else
                window.notify(target.name + ": " + copy("context limits were not saved"))
            return
        }
        const text = Context.changes(copy, target.contextLimits || Context.defaults(), save.limits)
        teams = teams.map(t => t.id !== save.team ? t : Object.assign({}, t, { contextLimits: save.limits,
            updates: [{ icon: "layers", text: text, detail: copy("You · the team"), when: "Just now" }].concat(t.updates) }))
        if (showing)
            contextDialog.accept()
        window.notify(target.name + ": " + copy("context limits saved"))
    }
    Timer { id: contextSaving; interval: 900; onTriggered: screen.finishContextSave() }
    // A new budget applies from the next automatic turn; the turns used stay counted. One that
    // leaves turns withdraws the budget question and resumes a team it paused.
    function changeTurnBudget(budget) {
        const resumes = team.paused && team.pausedReason === "budget" && automaticTurns < budget
        change({ turnBudget: budget,
            paused: resumes ? false : team.paused,
            pausedReason: resumes ? "" : team.pausedReason,
            decisions: resumes ? decisions.filter(d => d.kind !== "budget") : decisions,
            updates: [{ icon: "clock", text: copy("Automatic turns: %1, %2 used").arg(budget).arg(automaticTurns),
                        detail: copy("You · the team"), when: "Just now" }].concat(team.updates) })
        window.notify(resumes ? copy("Resumed ") + team.name + ": " + automaticTurns + copy(" of ") + budget + copy(" turns used")
                              : team.name + copy(" has ") + budget + copy(" automatic turns"))
    }

    Timer {
        id: goalTyping
        interval: 400
        onTriggered: {
            teamGoal.input.insert(teamGoal.text.length, "\n\nAsk @agent/")
            teamGoal.cursorPosition = teamGoal.text.length
        }
    }

    // `--open=new-team|add-member|task|handover` opens a dialog for review captures.
    function scheduleChecks() {
        const oldTeams = teams, oldIndex = teamIndex, oldStarted = window.started, oldEntries = window.scheduleStore.entries
        startNewTeam(""); teamName.text = "Website"; teamGoal.text = "Write a new post for the website"
        teamStart.preset(false); teamStart.previewRepeat()
        createButton.clicked()
        const created = team
        if (!created || !window.scheduleStore.forTeam(created.id).some(e => e.kind === "team-start")
            || !window.scheduleStore.forTeam(created.id).some(e => e.kind !== "team-start")) console.warn("QML schedule check: New team must save start and recurring work order")
        teams = oldTeams; teamIndex = oldIndex; window.started = oldStarted; window.scheduleStore.entries = oldEntries
    }
    function planningEvidenceChecks(state) {
        if (state === "planning-create" || state === "planning-create-off")
            return newTeamDialog.visible && planFirst.checked === (state === "planning-create")
        if (state === "planning-active")
            return !team.planning && team.mergedPlans.length === 1 && tasks.length === 2
        if (!team.planning || !planningPanel.visible || planningPanel.width <= 0)
            return false
        if (screen.window.width === 1024 && [1, 1.25].includes(Mock.zoom)
            && !planningPanel.checkFactsLayout(2))
            return false
        if (screen.window.width === 1440 && [1, 1.25].includes(Mock.zoom)
            && !planningPanel.checkFactsLayout(3))
            return false
        if (state === "planning-live") {
            const before = team.planning
            const zoom = Mock.zoom
            Mock.setDark(!Mock.dark)
            Mock.setZoom(zoom === 1.25 ? 1 : 1.25)
            const stable = team.planning === before && planningPanel.visible
            Mock.setFollowSystem(true)
            Mock.setZoom(zoom)
            if (!stable || team.planning !== before || !planningPanel.visible)
                return false
            planningPanel.planRequested()
            if (screen.window.screen !== "editor" || screen.window.editorFile !== before.path
                || screen.window.planningDocuments[before.path] !== before.markdown)
                return false
            screen.window.showScreen("teams")
            const revisedMarkdown = before.markdown + "\n\nRevision two includes the keyboard path."
            planningPanel.markdownSaved(revisedMarkdown)
            planningPanel.referenceRequested("decision")
            if (!screen.window.checkExistingPlanningTab(before.path, revisedMarkdown))
                return false
            screen.window.showScreen("teams")
            planningPanel.leaderRequested()
            const conversation = screen.window.conversation
            if (screen.window.screen !== "workspace" || conversation.transcript !== "team-planning"
                || conversation.number !== members.find(m => m.role === "leader").number
                || conversation.worktree !== before.branch || conversation.planningContext.number !== before.number
                || conversation.planningContext.path !== before.path)
                return false
            screen.window.showScreen("teams")
            if (!planningPanel.checkFocusedStageAction("submit") || team.planning.state !== "owner")
                return false
            for (const action of ["lock", "pass", "merge", "finish", "publish"])
                planningPanel.actionRequested(action)
            if (team.planning || team.mergedPlans.length !== 1 || tasks.length !== 1 || tasks[0].owner)
                return false
            planningPanel.reopenRequested()
            if (!team.planning || team.planning.number !== 2 || tasks[0].state !== "todo")
                return false
            planningPanel.leaderRequested()
            if (screen.window.conversation.planningContext.number !== 2
                || screen.window.conversation.worktree !== team.planning.branch)
                return false
            screen.window.showScreen("teams")
            for (const enabled of [false, true]) {
                openDialog(enabled ? "planning-create" : "planning-create-off")
                createButton.clicked()
                if (!!team.planning !== enabled || tasks.length || !members.some(m => m.role === "leader"))
                    return false
            }
            const firstRepository = team.repository
            planningPanel.markdownSaved("# First team's plan")
            const first = team.planning
            openDialog("planning-create")
            createButton.clicked()
            planningPanel.markdownSaved("# Second team's plan")
            const second = team.planning
            if (team.repository !== firstRepository || first.path === second.path || first.branch === second.branch
                || first.pr === second.pr || planningDocuments[first.path] !== first.markdown
                || planningDocuments[second.path] !== second.markdown)
                return false
            return true
        }
        return true
    }
    function scheduleEvidenceChecks(state, panel) {
        if (state === "scheduled" && (!team || team.id !== "website" || team.automaticTurns !== 0 || tasks.length || decisions.length || team.updates.length || scheduledUpdates.length)) return false
        if (panel === "new-team-repeat" && (!teamStart.recurring || teamStart.workOrder !== teamGoal.text)) return false
        if (panel === "new-team-members" && !(newTeamBody.contentY > 0 && Math.abs(newTeamBody.contentY + newTeamBody.height - newTeamBody.contentHeight) <= 1)) return false
        return true
    }
    // `--open=team-context-<state>`: the Context… dialog as a user would leave it.
    function openContext(state) {
        if (state === "no-reviewer")
            change({ members: members.filter(m => m.role !== "reviewer") })
        contextDialog.open()
        const controls = contextDialog.controls
        if (state === "preset")
            controls.leader.load(200000)
        else if (state === "custom")
            controls.leader.enter("250,000")
        else if (state === "invalid") {
            controls.leader.enter("90,000")
            controls.turns.enter("2")
        } else if (state === "native")
            ["leader", "reviewer", "developer", "turns", "idle"].forEach(kind => controls[kind].load(0))
        else if (state === "saving" || state === "error" || state === "refused") {
            // `refused` leaves the first Save to the user; `error` and `saving` have pressed it.
            contextSaveOutcome = state === "saving" ? "hold" : "fail"
            controls.leader.load(200000)
            if (state !== "refused")
                contextDialog.save()
        }
    }
    function openDialog(name) {
        if (name === "planning-create" || name === "planning-create-off") {
            startNewTeam("")
            teamName.text = "Customer onboarding"
            teamGoal.text = "Make the first workspace easier to find"
            planFirst.checked = name === "planning-create"
        }
        else if (["new-team-scheduled", "new-team-start-invalid", "new-team-repeat", "new-team-repeat-invalid", "new-team-members"].includes(name)) {
            startNewTeam("")
            teamName.text = "Website"
            teamGoal.text = "Write a new post for the website"
            teamStart.preset(false)
            if (name === "new-team-repeat") teamStart.previewRepeat()
            if (name === "new-team-members") { teamStart.previewRepeat(); Qt.callLater(() => newTeamBody.scrollToEnd()) }
            if (name === "new-team-start-invalid") { teamStart.date = "2026-11-13"; teamStart.time = "14:59"; newTeamDialog.tried = true; Qt.callLater(teamStart.focusProblem) }
            if (name === "new-team-repeat-invalid") { teamStart.previewRepeat(4); teamStart.repeatTime = "25:00"; teamStart.repeatHours = "0"; newTeamDialog.tried = true }
        }
        else if (name === "new-team")
            startNewTeam("")
        else if (name === "new-team-goal" || name === "new-team-unknown") {
            // A long goal with a mention drawn as a token, and the picker open on the next one;
            // `new-team-unknown` mentions a number no conversation has.
            startNewTeam("")
            teamName.text = "Onboarding rework"
            teamGoal.text = Fixtures.longTeamGoal + (name === "new-team-unknown" ? " Also @agent/9999." : "")
            teamGoal.cursorPosition = teamGoal.text.length
            teamGoal.focusInput()
            // Typed once the dialog has settled, as a user would: the picker opens below.
            if (name === "new-team-goal")
                goalTyping.start()
        }
        else if (name === "delete-team" && team)
            disbandDialog.open()
        else if (name === "turn-budget" && team)
            turnBudgetDialog.open()
        else if (name === "team-review" && team)
            reviewDialog.open()
        else if (name === "team-actions" && team)
            moreButton.clicked()
        else if (name.startsWith("team-context") && team)
            openContext(name.slice("team-context".length + 1))
        else if (name.startsWith("new-team-context")) {
            startNewTeam("")
            teamName.text = "Onboarding rework"
            if (name === "new-team-context-custom")
                newTeamMembers.row("leader").enter("250,000")
            if (name === "new-team-context-invalid") {
                newTeamMembers.row("leader").enter("90,000")
                // As after Create: every other wrong field says so too.
                teamName.text = ""
                teamBudget.text = "2"
                newTeamDialog.tried = true
            }
            if (name === "new-team-context-native")
                ["leader", "developer", "reviewer"].forEach(role => newTeamMembers.row(role).load(0))
            if (name === "new-team-context-no-reviewer")
                newTeamDialog.plan = newTeamDialog.withRole("reviewer", { count: 0 })
            Qt.callLater(() => newTeamBody.scrollToEnd())
        }
        else if (name === "remove-member" && team)
            startRemove(team.id, "8215")
        else if (name === "add-member" && team)
            addMemberDialog.open()
        else if (name === "add-reviewer" && team) {
            addMemberDialog.chooseRole("reviewer")
            addMemberDialog.open()
        }
        else if (name === "member-agent" && team) {
            addMemberDialog.open()
            memberAgentDialog.target = ""
            memberAgentDialog.open()
        }
        else if (name === "team-created") {
            // What Create leaves: the team with its planned members.
            startNewTeam("")
            teamName.text = "Onboarding rework"
            teamGoal.text = "Make the first run explain itself."
            createButton.clicked()
        }
        else if (name === "team-agent") {
            startNewTeam("")
            memberAgentDialog.target = "developer"
            memberAgentDialog.open()
        }
        else if (name === "reviewer-agent") {
            // The reviewer's picker: Claude only.
            startNewTeam("")
            memberAgentDialog.target = "reviewer"
            memberAgentDialog.open()
        }
        // T-55: a decision answered in the user's own words, and the daemon's refusal of it.
        else if ((name === "decision-other" || name === "decision-other-refused") && decisions.length > 0) {
            openOther(decisions[0].id)
            otherText = "Neither: keep the current flow until the pilot ends."
            if (name === "decision-other-refused")
                otherError = copy("The decision ") + decisions[0].id + copy(" was already answered.")
        }
        else if (name === "task")
            showTask(tasks.some(t => t.id === "T-3") && team.id !== "pilot" ? "T-3" : tasks[0].id)
        else if (name === "handover")
            startHandover(tasks.find(t => t.id === "T-3"))
        // T-37: the confirmation of a done task's worktree removal, and the daemon's refusal of
        // one that has uncommitted changes, shown in the dialog after Remove.
        // `remove-worktree-note` is a removal after which a conversation could not be moved
        // out of the folder: the dialog stays and names it.
        else if ((name === "remove-worktree" || name === "remove-worktree-refused" || name === "remove-worktree-note") && doneWorktrees.length > 0) {
            startRemoveWorktree(doneWorktrees[0])
            if (name === "remove-worktree-refused")
                removeWorktreeDialog.refusal = Fixtures.dirtyWorktreeRefusal
            if (name === "remove-worktree-note")
                removeWorktreeDialog.note = Fixtures.unmovedConversationNote
        }
        // T-62: the confirmation of Remove all…, and the page after a run that kept one
        // worktree with git's reason.
        else if (name === "remove-all" && doneWorktrees.length > 0)
            removeAllDialog.open()
        else if (name === "remove-all-kept" && doneWorktrees.length > 0)
            removeAllWorktrees({ [doneWorktrees[0].id]: Fixtures.dirtyWorktreeRefusal })
    }
    function openEveryOverlay() {
        for (const dialog of [newTeamDialog, addMemberDialog, taskDialog, handoverDialog, disbandDialog, contextDialog, removeDialog, removeWorktreeDialog, removeAllDialog]) {
            if (dialog === taskDialog || dialog === handoverDialog)
                openTask = handover = Fixtures.teams[0].tasks[2]
            dialog.open()
            dialog.close()
        }
        openTask = handover = null
    }

    // The sidebar's entry points: a repository's New team, and a team folder's Add member,
    // Delete team and a member row's Remove from team.
    function startNewTeam(repository) {
        newTeamDialog.repository = repository || Fixtures.repositories[0].name
        newTeamDialog.open()
    }
    function startAddMember(id, number) {
        showTeam(id)
        if (!team)
            return
        if (!full)
            addMemberDialog.open()
    }
    function startDelete(id) {
        showTeam(id)
        if (team)
            disbandDialog.open()
    }
    function startRemove(id, number) {
        showTeam(id)
        const who = member(number)
        if (!who || keeps(who) !== "")
            return
        removeDialog.who = who
        removeDialog.open()
    }

    // T-37: the user removes a done task's worktree, only after confirming; the daemon runs
    // git worktree remove without force and prune, and the task keeps its branch.
    function startRemoveWorktree(entry) {
        removeWorktreeDialog.entry = entry
        removeWorktreeDialog.refusal = ""
        removeWorktreeDialog.note = ""
        removeWorktreeDialog.open()
    }
    function removeWorktree(id) {
        const entry = doneWorktrees.find(w => w.id === id)
        if (!entry)
            return false
        change({ storage: Object.assign({}, storage, { worktrees: doneWorktrees.filter(w => w.id !== id) }) })
        changeTask(id, { worktree: "" }, copy("You removed the worktree ") + entry.path)
        // A summary that still says this one was kept is not true any more.
        if (!removingAll && removalOutcome && removalOutcome.kept[id] !== undefined)
            removalOutcome = null
        return true
    }

    // T-62: every listed worktree through the same removal, one after another. `refused` maps
    // a task id to the daemon's reason for keeping it, as a refusal would say it.
    function removeAllWorktrees(refused) {
        const outcome = { removed: [], kept: {} }
        for (const entry of doneWorktrees.slice()) {
            if (refused && refused[entry.id])
                outcome.kept[entry.id] = refused[entry.id]
            else if (removeWorktree(entry.id))
                outcome.removed.push(entry.id)
        }
        removalOutcome = outcome
        return outcome
    }
    function removalSummary(outcome) {
        if (!outcome)
            return ""
        const kept = Object.keys(outcome.kept).length
        const done = copy("Removed ") + count(outcome.removed.length, "worktree", "worktrees") + "."
        return kept === 0 ? done : done + copy(" Kept ") + kept + (kept === 1 ? copy(" with its reason.") : copy(" with their reasons."))
    }
    function totalSize(entries) {
        return entries.reduce((sum, e) => sum + parseFloat(e.size), 0).toFixed(1) + " GB"
    }

    // The sidebar's team folder opens its team.
    function showTeam(id) {
        const index = teams.findIndex(t => t.id === id)
        if (index < 0)
            return
        teamIndex = index
        filter = ""
    }

    function showTask(id) {
        const task = tasks.find(t => t.id === id)
        if (!task)
            return
        openTask = task
        taskDialog.open()
    }
    function startHandover(task) {
        if (!task)
            return
        handover = task
        handoverDialog.open()
    }

    // A decision answered in the conversation that asked it.
    function answerDecision(id, option) {
        const home = teams.find(t => t.decisions.some(d => d.id === id))
        if (!home) return
        showTeam(home.id)
        decide(decisions.find(d => d.id === id), option)
    }
    // The user's answer goes to the leader and to the owner of the task it blocks.
    function decide(decision, option) {
        window.flows.attention.answer(decision.id, option)
        // The daemon's own decisions act on the team instead of going to a member.
        if (decision.kind === "merge" || decision.kind === "budget") {
            const yes = option === decision.options[0]
            change({
                decisions: decisions.filter(d => d.id !== decision.id),
                paused: decision.kind === "budget" ? !yes : team.paused,
                automaticTurns: decision.kind === "budget" && yes ? 0 : automaticTurns,
                pausedReason: decision.kind === "budget" && yes ? "" : team.pausedReason,
                tasks: tasks.map(t => t.id !== decision.task || !yes ? t : Object.assign({}, t, { state: "done",
                    history: t.history.concat([{ when: "Just now", text: copy("You merged ") + t.id + copy(" into ") + team.branch }]) })),
                updates: [{ icon: "check", text: decision.id + copy(" decided: ") + option, detail: copy("You · the team"), when: "Just now" }]
                    .concat(team.updates)
            })
            screen.window.notify(decision.kind === "merge" ? (yes ? copy("Merged ") + decision.task : copy("Kept ") + decision.task + copy(" ready"))
                                                           : (yes ? copy("Resumed ") + team.name : copy("The team stays paused")))
            return
        }
        const task = tasks.find(t => t.id === decision.task)
        const blocked = task && task.state === "blocked"
        change({
            decisions: decisions.filter(d => d.id !== decision.id),
            tasks: tasks.map(t => t.id !== decision.task ? t : Object.assign({}, t, {
                state: blocked ? "doing" : t.state, decision: "",
                history: t.history.concat([{ when: "Just now", text: copy("You decided ") + decision.id + ": " + option }]) })),
            members: members.map(m => blocked && m.number === task.owner
                ? Object.assign({}, m, { state: "working", now: task.id + copy(" · resumed with your decision") }) : m),
            updates: [{ icon: "check", text: decision.id + copy(" decided: ") + option,
                        detail: copy("You · sent to ") + reference(decision.askedBy)
                                + (task && task.owner && task.owner !== decision.askedBy ? copy(" and ") + reference(task.owner) : ""),
                        when: "Just now" }].concat(team.updates)
        })
        screen.window.notify(copy("Sent to ") + reference(decision.askedBy))
    }

    // T-55: "Other…", the user's own answer written on the card. One card writes at a time;
    // `otherError` is the daemon's refusal, shown on the card with the text kept.
    property string otherDecision: ""
    property string otherText: ""
    property string otherError: ""
    function openOther(id) {
        otherDecision = id
        otherText = ""
        otherError = ""
    }
    function cancelOther() {
        otherDecision = ""
        otherText = ""
        otherError = ""
    }
    // Sends the written answer as the decision's choice; `refusal` stands for the daemon's.
    function sendOther(decision, text, refusal) {
        const answer = text.trim()
        if (answer === "")
            return false
        if (refusal) {
            otherError = refusal
            return false
        }
        cancelOther()
        decide(decision, answer)
        return true
    }

    function openConversation(number) {
        const found = window.findConversation(number)
        if (!found) return
        const leader = members.find(m => m.role === "leader")
        if (team && team.planning && leader && number === leader.number)
            window.openPlanningLeader(found.repository, found.conversation, team.name, team.goal, team.planning)
        else
            window.openConversation(found.repository, found.conversation)
    }

    // Every change to a team goes through these, so the dialogs, the sidebar and --smoke's
    // checks (selfCheck) share the rules: one leader, one or two reviewers, one to
    // Fixtures.mostDevelopers developers, and a conversation on one team of its own repository.
    function developersOf(team) { return team.members.filter(m => m.role === "developer").length }
    function agentOf(planned) {
        const provider = Fixtures.providers.find(p => p.id === planned.provider)
        return { id: planned.provider, label: provider ? provider.label : planned.provider,
                 model: planned.model, effort: planned.effort }
    }
    // A member whose conversation starts now, in `repository`.
    function newMember(repository, role, name, agent, lane) {
        const conversation = window.startConversation(repository, name, agent)
        return { number: conversation.number, title: name, role: role,
                 provider: agent.label + " · " + agent.model, lane: lane || "",
                 reviews: [], state: "idle",
                 now: role === "leader" ? copy("Waiting for the goal") : role === "reviewer" ? copy("No review yet")
                    : lane ? copy("No task yet") : copy("No lane yet") }
    }
    // `plan` is { leader, developer, reviewer }, each { count, provider, model, effort }.
    // `budget` is the team's own automatic turns; without one it takes Settings → Teams.
    // `review` is { rounds, place, fixesMinor }; without one, two passes on the board, and minor
    // fixes without another pass.
    // `context` is a TeamContext.js record; without one, every limit starts from its default.
    function createTeam(repository, name, goal, branch, leaderWrites, plan, merges, permission, budget, review, planning, context) {
        const developers = Math.max(1, Math.min(Fixtures.mostDevelopers, plan.developer.count))
        const members = [newMember(repository, "leader", "Lead " + name, agentOf(plan.leader))]
        for (let i = 1; i <= developers; ++i)
            members.push(newMember(repository, "developer", "Developer " + i, agentOf(plan.developer)))
        const reviewers = Math.max(0, Math.min(Fixtures.mostReviewers, plan.reviewer.count))
        for (let i = 1; i <= reviewers; ++i)
            members.push(newMember(repository, "reviewer", reviewers === 1 ? "Reviewer" : "Reviewer " + i,
                                   agentOf(plan.reviewer)))
        let id = ""
        do {
            id = "team-" + (++teamsCreated)
        } while (teams.some(t => t.id === id))
        teams = teams.concat([{
            id: id, name: name, goal: goal || copy("No goal yet."), repository: repository, branch: branch,
            paused: false, merges: merges || "leader", permission: permission || "Workspace",
            turnBudget: budget || Fixtures.turnBudget, automaticTurns: 0,
            reviewRounds: review && review.rounds >= 1 && review.rounds <= 5 ? review.rounds : 2,
            reviewPlace: review && review.place === "pull_request" ? "pull_request" : "board",
            developerFixesMinor: !review || review.fixesMinor !== false,
            contextLimits: Object.assign(Context.defaults(), context || {}),
            leaderWrites: leaderWrites, members: members,
            planningDemo: !!planning, planning: planning ? Planning.round(id, 1, ++nextPlanningPullRequest) : null,
            tasks: [], decisions: [], updates: [] }])
        teamIndex = teams.length - 1
        filter = ""
        window.notify(copy("Created ") + name + copy(" and started ") + members.length + copy(" conversations"))
        return id
    }
    // One more developer for the current team, as a new conversation.
    function addDeveloper(name, lane, agent) {
        if (!team || full)
            return ""
        const member = newMember(team.repository, "developer", name, agent, lane)
        change({ members: members.concat([member]) })
        window.notify(copy("Added ") + reference(member.number) + copy(" as a developer"))
        return member.number
    }
    // A second reviewer for the current team, as a new conversation (T-23): each task in
    // review then goes to one of the two.
    function addReviewer(agent, name) {
        if (!team || reviewers >= Fixtures.mostReviewers)
            return ""
        const member = newMember(team.repository, "reviewer", name || "Reviewer " + (reviewers + 1), agent)
        change({ members: members.concat([member]) })
        window.notify(copy("Added ") + reference(member.number) + (reviewers > 1 ? copy(" as a second reviewer") : copy(" as the reviewer")))
        return member.number
    }
    // A conversation that exists joins from the sidebar (dropped on the folder, or from its
    // menu), as a developer with no lane yet.
    function join(id, number) {
        const index = teams.findIndex(t => t.id === id)
        if (index < 0 || teams.some(t => t.members.some(m => m.number === number)))
            return false
        const target = teams[index]
        const found = window.conversationsOf(target.repository).find(c => c.number === number)
        if (!found) {
            window.notify(copy("Only a conversation of ") + target.repository + copy(" can join ") + target.name)
            return false
        }
        if (developersOf(target) >= Fixtures.mostDevelopers) {
            window.notify(target.name + copy(" already has ") + Fixtures.mostDevelopers + copy(" developers"))
            return false
        }
        const next = teams.slice()
        next[index] = Object.assign({}, target, { members: target.members.concat([{
            number: found.number, title: found.title, role: "developer",
            provider: (found.provider || "Claude") + " · " + (found.model || "Opus 5.5"),
            lane: "", reviews: [], state: "idle", now: copy("No lane yet") }]) })
        teams = next
        window.notify(copy("Added @agent/") + number + copy(" to ") + target.name + copy(" as a developer"))
        return true
    }
    // Why a member of the current team cannot be removed; "" when it can.
    function keeps(who) {
        return !who ? "" : who.role === "leader" ? copy("A team keeps its leader")
             : who.role === "reviewer" ? (reviewers <= 1 ? copy("A team keeps at least one reviewer: add another before removing this one") : "")
             : developers <= 1 ? copy("A team keeps at least one developer") : ""
    }
    // The conversation stays, among its repository's own; its open tasks become unassigned.
    function removeMember(number) {
        const who = member(number)
        if (!who || keeps(who) !== "")
            return false
        change({
            members: members.filter(m => m.number !== who.number)
                .map(m => m.role !== "reviewer" ? m : Object.assign({}, m, { reviews: (m.reviews || []).filter(l => l !== who.lane) })),
            tasks: tasks.map(t => t.owner !== who.number || t.state === "done" ? t : Object.assign({}, t, {
                owner: "", state: t.state === "review" ? "review" : "todo",
                history: t.history.concat([{ when: "Just now", text: copy("You removed ") + reference(who.number) + copy(" from the team; the task is unassigned") }]) }))
        })
        window.notify(copy("Removed ") + reference(who.number) + copy(" from ") + team.name)
        return true
    }
    // Its conversations stay, among their repository's own.
    function deleteTeam() {
        const name = team.name
        const next = teams.filter((t, i) => i !== teamIndex)
        teamIndex = 0
        teams = next
        window.notify(copy("Deleted ") + name)
    }

    // --smoke runs these after its pointer drag; each entry of the result is a broken rule.
    function selfCheck() {
        const failures = []
        const check = (ok, text) => { if (!ok) failures.push(text) }
        const repository = Fixtures.repositories[0].name
        const other = Fixtures.repositories[1].name
        const plan = { leader: { count: 1, provider: "claude", model: "Opus 5.5", effort: "High" },
                       developer: { count: 2, provider: "codex", model: "GPT-5.6 Luna", effort: "Medium" },
                       reviewer: { count: 1, provider: "claude", model: "Opus 5.5", effort: "High" } }
        const loose = number => !teams.some(t => t.members.some(m => m.number === number))
                                && !!window.findConversation(number)

        // A removed member and a deleted team leave their conversations.
        const a = createTeam(repository, "Check A", "", "develop", true, plan)
        const started = team.members.map(m => m.number)
        check(started.length === 4, "a new team has a leader, two developers and a reviewer")
        check(team.merges === "leader", "the leader merges a new team's tasks unless the user chose to")
        change({ merges: "user" })
        check(team.merges === "user" && team.members.length === 4, "who merges is a setting of the team")
        const added = addDeveloper("Check lane", "Check", agentOf(plan.developer))
        check(removeMember(added) && loose(added), "a removed developer stays as a conversation")
        // Ids stay unique after a deletion.
        const b = createTeam(repository, "Check B", "", "develop", true, plan)
        showTeam(a)
        deleteTeam()
        check(started.every(loose), "a deleted team's conversations stay")
        const c = createTeam(repository, "Check C", "", "develop", true, plan)
        check(teams.filter(t => t.id === c).length === 1 && b !== c, "team ids are unique after a deletion")
        // One to five developers.
        showTeam(c)
        for (let i = 0; i < Fixtures.mostDevelopers + 2; ++i)
            addDeveloper("Check " + i, "Check " + i, agentOf(plan.developer))
        check(developers === Fixtures.mostDevelopers, "a team has at most five developers")
        check(!join(c, "4822"), "a full team takes no dropped conversation")
        for (const m of members.slice())
            removeMember(m.number)
        check(developers === 1 && !!leader && reviewers === 1, "a team keeps its leader, its reviewer and one developer")
        // T-23: one or two reviewers; the last one stays.
        const second = addReviewer(agentOf(plan.reviewer))
        check(second !== "" && reviewers === 2, "a team takes a second reviewer")
        check(addReviewer(agentOf(plan.reviewer)) === "" && reviewers === 2, "a team has at most two reviewers")
        check(removeMember(second) && loose(second) && reviewers === 1, "one of two reviewers can be removed")
        check(!removeMember(members.find(m => m.role === "reviewer").number), "a team keeps its last reviewer")
        const pair = createTeam(repository, "Check F", "", "develop", true,
                                Object.assign({}, plan, { reviewer: Object.assign({}, plan.reviewer, { count: 2 }) }))
        check(reviewers === 2 && members.length === 5, "New team starts two reviewers when asked")
        showTeam(pair)
        deleteTeam()
        // A conversation joins only a team of its own repository.
        const far = createTeam(other, "Check D", "", "main", true, plan)
        check(!join(far, "4822"), "a conversation of another repository cannot join")
        // ADR 0114, open point 2: the global budget, a team's own, and a change while it runs.
        const global = Fixtures.turnBudget
        check(["4", "201", "7.5", "", "forty"].every(v => Fixtures.turnBudgetError(v) !== "")
              && ["5", "40", "200"].every(v => Fixtures.turnBudgetError(v) === ""),
              "automatic turns are a whole number from 5 to 200")
        const own = createTeam(repository, "Check E", "", "develop", true, plan, "leader", "", 12)
        check(turnBudget === 12, "a team created with its own budget keeps it")
        check(reviewRounds === 2 && reviewPlace === "board", "a new team reviews in two passes on the board")
        check(developerFixesMinor, "a new team's minor fixes need no other pass")
        changeReview(2, "board", false)
        check(!developerFixesMinor && team.updates.length === 1
              && team.updates[0].text.indexOf("Every fix") === 0, "the team can send every fix to review")
        changeReview(1, "pull_request")
        check(reviewRounds === 1 && reviewPlace === "pull_request"
              && team.updates[0].text.indexOf("Max review passes: 1") === 0, "the team's review is a setting it changes")
        changeReview(5, "board")
        check(!developerFixesMinor, "changing the passes keeps the minor fixes' setting")
        check(reviewRounds === 5 && team.updates[0].text.indexOf("Max review passes: 5") === 0,
              "a team allows up to five review passes per PR")
        Fixtures.turnBudget = 70
        const taken = createTeam(repository, "Check F", "", "develop", true, plan)
        check(turnBudget === 70, "a team created without a budget takes Settings › Teams")
        showTeam(own)
        check(turnBudget === 12, "changing Settings › Teams changes no existing team")
        Fixtures.turnBudget = global
        change({ paused: true, pausedReason: "budget", automaticTurns: 12,
                 decisions: [budgetDecision].concat(decisions) })
        check(team.paused && decisions.some(d => d.kind === "budget")
              && budgetDecision.options[0] === "Continue (12 more turns)", "the budget question uses the team's budget")
        changeTurnBudget(20)
        check(!team.paused && !decisions.some(d => d.kind === "budget") && automaticTurns === 12
              && turnBudget === 20, "a budget that leaves turns resumes the team and keeps the turns used")
        const reviewed = createTeam(repository, "Check G", "", "develop", true, plan, "leader", "", 0,
                                    { rounds: 4, place: "pull_request", fixesMinor: false })
        check(reviewRounds === 4 && reviewPlace === "pull_request" && !developerFixesMinor,
              "New team chooses the passes, the place and the minor fixes")
        // A team without a reviewer (its leader reviews), and context limits chosen at creation.
        const alone = createTeam(repository, "Check H", "", "develop", true,
                                 Object.assign({}, plan, { reviewer: Object.assign({}, plan.reviewer, { count: 0 }) }),
                                 "leader", "", 0, null, false, { leader: 0, developer: 200000 })
        check(reviewers === 0 && members.length === 3 && !reviewQueue, "New team starts without a reviewer when asked")
        check(contextLimits.leader === 0 && contextLimits.developer === 200000 && contextLimits.reviewer === 0
              && contextLimits.turns === 12 && contextLimits.idle === 60, "New team chooses the context limits")
        for (const id of [b, c, far, own, taken, reviewed, alone]) {
            showTeam(id)
            deleteTeam()
        }
        showTeam("release")
        // T-37: the disk warning's two levels, and a confirmed removal of a done worktree.
        const before = { storage: storage, tasks: tasks }
        for (const [value, level] of [[Fixtures.diskWarnGb, ""], [Fixtures.diskWarnGb - 0.1, "low"],
                                      [Fixtures.diskStopGb, "low"], [Fixtures.diskStopGb - 0.1, "stop"]]) {
            change({ storage: Object.assign({}, storage, { free: value }) })
            check(diskLevel === level, "the disk warning is " + (level || "off") + " at " + value + " GB")
        }
        change(before)
        const kept = doneWorktrees
        check(removeWorktree("T-2") && doneWorktrees.length === kept.length - 1
              && tasks.find(t => t.id === "T-2").worktree === "", "a removed worktree leaves the offer and the task")
        check(!removeWorktree("T-2"), "a worktree is removed once")
        change(before)
        const all = doneWorktrees.length
        const outcome = removeAllWorktrees({})
        check(outcome.removed.length === all && doneWorktrees.length === 0, "Remove all removes every listed worktree")
        change(before)
        const mixed = removeAllWorktrees({ "T-2": Fixtures.dirtyWorktreeRefusal })
        check(mixed.kept["T-2"] === Fixtures.dirtyWorktreeRefusal && doneWorktrees.some(w => w.id === "T-2"),
              "a refused worktree stays listed with its reason")
        removeWorktree("T-2")
        check(removalOutcome === null, "removing a kept worktree by hand drops the old summary")
        change(before)
        removeAllWorktrees({})
        check(removalOutcome !== null && doneWorktrees.length === 0,
              "the summary stays after every worktree was removed")
        removalOutcome = null
        change(before)
        // T-55: Other writes the answer; blank text is not sent; a refusal keeps the text.
        const asked = decisions.find(d => d.kind !== "merge" && d.kind !== "budget")
        check(!!asked, "a team decision to answer in your own words")
        if (asked) {
            const open = { decisions: decisions, tasks: tasks, members: members, updates: team.updates }
            openOther(asked.id)
            check(!sendOther(asked, "   ") && otherDecision === asked.id, "Other sends nothing while blank")
            cancelOther()
            check(otherDecision === "" && decisions.some(d => d.id === asked.id), "Cancel puts the card back")
            openOther(asked.id)
            otherText = "Neither: use Adyen\nfor the fees"
            check(!sendOther(asked, otherText, "The decision was already answered.")
                  && otherError !== "" && otherText.startsWith("Neither"), "a refusal shows and keeps the text")
            check(sendOther(asked, otherText) && !decisions.some(d => d.id === asked.id)
                  && team.updates[0].text === asked.id + " decided: Neither: use Adyen\nfor the fees",
                  "Other answers the decision with the written text")
            change(open)
        }
        return failures
    }

    component DialogBody: TeamDialogBody {}
    component Label: Text {
        color: FaifoTheme.t.textMain
        font.family: FaifoTheme.fontFamily
        font.pixelSize: screen.px(13)
        elide: Text.ElideRight
    }
    component Mono: Label {
        font.family: FaifoTheme.monoFontFamily
        font.pixelSize: screen.px(12)
        font.weight: Font.Medium
        color: FaifoTheme.t.textSecondary
    }
    component SectionTitle: Item {
        property string title
        property string count
        default property alias trailing: trailingRow.data
        width: parent.width
        height: screen.px(28)
        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: screen.px(10)
            Label { anchors.verticalCenter: parent.verticalCenter; text: title; font.pixelSize: screen.px(17); font.weight: Font.Medium }
            Label { anchors.verticalCenter: parent.verticalCenter; text: count; color: FaifoTheme.t.textSecondary }
        }
        Row { id: trailingRow; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: screen.px(8) }
    }
    component Panel: Rectangle {
        width: parent.width
        radius: screen.px(7)
        color: FaifoTheme.t.panelBg
        border.color: FaifoTheme.t.panelBorder
    }
    // A fact of a task: a muted label over its value.
    component Fact: Column {
        property string label
        property string value
        property bool mono: false
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Layout.alignment: Qt.AlignTop
        spacing: screen.px(4)
        Label { width: parent.width; text: label; color: FaifoTheme.t.textMuted; font.pixelSize: screen.px(12) }
        Label {
            width: parent.width
            text: value || "–"
            // Three facts share a row, so a long branch or worktree wraps (at - or /) instead of being cut.
            wrapMode: Text.Wrap
            maximumLineCount: 2
            font.family: mono && value ? FaifoTheme.monoFontFamily : FaifoTheme.fontFamily
            font.weight: mono && value ? Font.Medium : Font.Normal
        }
    }

    FaifoEmptyState {
        visible: !screen.team
        anchors.centerIn: parent
        width: Math.min(parent.width - screen.px(84), screen.px(520))
        iconName: "bot"
        title: screen.copy("No team yet")
        message: screen.copy("A team gives several conversations one goal. A leader assigns the tasks, each developer owns a part of the code, and a reviewer checks their pull requests.")
        actionText: screen.copy("Create a team")
        actionIcon: "plus"
        onActionTriggered: screen.startNewTeam("")
    }

    Basic.ScrollView {
        id: scroll
        visible: !!screen.team
        anchors.fill: parent
        anchors.rightMargin: teamDetails.visible ? teamDetails.width + 1 : 0
        contentWidth: availableWidth
        contentHeight: content.y + content.height
        // --scroll: start part of the way down, for review captures.
        Timer {
            running: Mock.initialScroll >= 0 && Mock.initialScreen === "teams"
            interval: 250
            onTriggered: scroll.contentItem.contentY = Mock.initialScroll
                         * Math.max(0, scroll.contentItem.contentHeight - scroll.height)
        }

        Column {
            id: content
            x: Math.max(screen.px(42), (scroll.availableWidth - width) / 2)
            y: screen.px(screen.releaseBoard ? 16 : screen.team && screen.team.planningDemo ? 24 : 38)
            width: Math.min(scroll.availableWidth - screen.px(84), screen.px(1120))
            spacing: screen.px(screen.releaseBoard ? 6 : 18)
            bottomPadding: screen.px(screen.releaseBoard ? 8 : 40)

            PageHeading {
                width: parent.width
                wrapTitle: teamDetails.visible || !!(screen.team && screen.team.planningDemo)
                stackActions: teamDetails.visible && width < screen.px(410)
                eyebrow: screen.team && screen.team.paused ? screen.copy("TEAM · PAUSED") : screen.copy("TEAM")
                title: screen.team ? screen.team.name : ""
                FaifoButton {
                    anchors.verticalCenter: parent.verticalCenter
                    text: screen.copy("Add member")
                    iconName: "plus"
                    enabled: !screen.full
                    onClicked: addMemberDialog.open()
                }
                PullRequestsButton {
                    objectName: "teamPullRequests"
                    anchors.verticalCenter: parent.verticalCenter
                    hasOpenPullRequests: screen.window.flows.requestsFor(Fixtures.pullRequests, screen.pullRequestTeamId, "", "").some(r => r.state === "Open")
                    onClicked: screen.openPullRequests()
                }
                FaifoIconButton {
                    id: moreButton
                    anchors.verticalCenter: parent.verticalCenter
                    iconName: "more"
                    text: screen.copy("Team actions")
                    onClicked: teamMenu.popup(moreButton, moreButton.width - teamMenu.width, moreButton.height + screen.px(4))
                }
            }

            TeamPlanningPanel {
                id: planningPanel
                width: parent.width
                visible: !!round || !!(screen.team && screen.team.planningDemo)
                mergedPlans: screen.team && screen.team.mergedPlans ? screen.team.mergedPlans : []
                runningTasks: screen.tasks.filter(t => t.state === "doing").map(t => t.id)
                waitingCount: screen.tasks.filter(t => t.state === "todo").length
                onFocusRequested: control => {
                    const flick = scroll.contentItem
                    const top = control.mapToItem(content, 0, 0).y + content.y
                    if (top < flick.contentY)
                        flick.contentY = Math.max(0, top - screen.px(12))
                    else if (top + control.height > flick.contentY + flick.height)
                        flick.contentY = Math.min(flick.contentHeight - flick.height,
                            top + control.height - flick.height + screen.px(12))
                }
                onReopenRequested: screen.reopenPlanning()
                onHistoryRequested: plan => screen.window.openPlanningDocument(plan.path)
                round: screen.team && screen.team.planning ? screen.team.planning : null
                reviewer: {
                    const member = screen.members.find(m => m.role === "reviewer")
                    return member ? member.title : "Not selected"
                }
                onLeaderRequested: {
                    const leader = screen.members.find(m => m.role === "leader")
                    if (leader) screen.openConversation(leader.number)
                }
                onMarkdownSaved: markdown => screen.change({ planning: Planning.draft(round, markdown) })
                onActionRequested: action => screen.planningAction(action)
                onPlanRequested: screen.window.openPlanningDocument(round.path)
                onReferenceRequested: kind => screen.window.openPlanningReference(kind, round)
            }

            TeamSchedules { visible: !screen.releaseBoard && !(screen.team && screen.team.planning); width: parent.width; window: screen.window; team: screen.team; language: screen.teamLanguage }

            // The goal whole, folded after three lines (ADR 0114); a mention opens its
            // conversation. Everywhere else the goal keeps one line.
            FaifoExpandableText {
                id: teamGoalText
                toggleButton.text: expanded ? screen.copy("Show less") : screen.copy("Show more")
                objectName: "teamPageGoal"
                width: parent.width
                visible: text !== ""
                text: screen.team ? (screen.releaseBoard ? screen.team.goal.split("\n\n")[0] : screen.team.goal) : ""
                foldedLines: 3
                mentionTitles: {
                    const titles = {}
                    for (const repository of Fixtures.repositories)
                        for (const conversation of repository.conversations || [])
                            titles[conversation.number] = conversation.title
                    return titles
                }
                onMentionActivated: number => screen.openConversation(number)
            }

            // Where the team works, and how far it is.
            Flow {
                width: parent.width
                spacing: screen.px(18)
                Row {
                    spacing: screen.px(6)
                    FaifoIcon { anchors.verticalCenter: parent.verticalCenter; name: "folder"; box: screen.px(13); color: FaifoTheme.t.textMuted }
                    Label { text: screen.team ? screen.team.repository : ""; color: FaifoTheme.t.textSecondary }
                }
                Row {
                    spacing: screen.px(6)
                    FaifoIcon { anchors.verticalCenter: parent.verticalCenter; name: "branch"; box: screen.px(13); color: FaifoTheme.t.textMuted }
                    Mono { anchors.verticalCenter: parent.verticalCenter; text: screen.team ? screen.team.branch : "" }
                }
                Row {
                    spacing: screen.px(6)
                    FaifoIcon { anchors.verticalCenter: parent.verticalCenter; name: "pull-request"; box: screen.px(13); color: FaifoTheme.t.textMuted }
                    Label { text: screen.team && screen.team.merges === "user" ? screen.copy("You merge tasks") : screen.copy("The leader merges tasks"); color: FaifoTheme.t.textSecondary }
                }
                Row {
                    spacing: screen.px(6)
                    FaifoIcon { anchors.verticalCenter: parent.verticalCenter; name: "eye"; box: screen.px(13); color: FaifoTheme.t.textMuted }
                    Label {
                        objectName: "teamReview"
                        text: screen.reviewText(screen.reviewRounds, screen.reviewPlace)
                        color: FaifoTheme.t.textSecondary
                    }
                }
                Row {
                    spacing: screen.px(6)
                    FaifoIcon { anchors.verticalCenter: parent.verticalCenter; name: "clock"; box: screen.px(13); color: FaifoTheme.t.textMuted }
                    Label {
                        objectName: "teamTurns"
                        text: screen.automaticTurns + screen.copy(" of ") + screen.turnBudget + screen.copy(" automatic turns used")
                        color: FaifoTheme.t.textSecondary
                    }
                }
                Label {
                    visible: screen.tasks.length > 0
                    text: screen.doneTasks + screen.copy(" of ") + screen.count(screen.tasks.length, "task", "tasks") + screen.copy(" done")
                    color: FaifoTheme.t.textSecondary
                }
            }

            FaifoBanner {
                objectName: "teamPausedBanner"
                width: parent.width
                visible: !!screen.team && screen.team.paused
                tone: FaifoTheme.BannerTone.Warning
                title: screen.team && screen.team.pausedReason === "budget"
                       ? screen.copy("Paused: the team used its automatic turns") : screen.copy("Paused")
                message: screen.copy("No member starts a turn on its own. Messages to members wait and arrive in order when you resume.")
                actionText: screen.copy("Resume")
                onActionTriggered: {
                    screen.change({ paused: false, pausedReason: "",
                        decisions: screen.decisions.filter(d => d.kind !== "budget") })
                    screen.window.notify(screen.copy("Resumed ") + screen.team.name)
                }
            }

            FaifoBanner {
                width: parent.width
                visible: screen.reviewQueue
                tone: FaifoTheme.BannerTone.Info
                title: screen.count(screen.developers, "developer", "developers") + screen.copy(" share one reviewer")
                message: screen.copy("Reviews will queue. A reviewer keeps up with two or three developers; a second reviewer shortens the queue.")
                actionText: screen.copy("Add a second reviewer")
                onActionTriggered: screen.openDialog("add-reviewer")
            }

            // T-37: the free space of the disk under the team's worktrees, at two levels.
            FaifoBanner {
                objectName: "teamDiskBanner"
                width: parent.width
                visible: screen.diskLevel !== ""
                tone: screen.diskLevel === "stop" ? FaifoTheme.BannerTone.Danger : FaifoTheme.BannerTone.Warning
                title: screen.diskLevel === "stop"
                       ? screen.copy("Builds should stop: ") + screen.gb(screen.storage.free) + screen.copy(" free")
                       : screen.diskLevel === "low" ? screen.copy("Disk space is low: ") + screen.gb(screen.storage.free) + screen.copy(" free") : ""
                message: screen.diskLevel === "stop"
                         ? screen.copy("The disk that holds this team's worktrees has less than ") + Fixtures.diskStopGb + screen.copy(" GB free, so a build may fill it. Free space before the next build; nothing is paused or removed for you.")
                         : screen.copy("The disk that holds this team's worktrees has less than ") + Fixtures.diskWarnGb + screen.copy(" GB free. Remove the worktrees of done tasks below, or free space, before builds fill it.")
            }

            Item { width: 1; height: screen.px(4) }

            // What only the user can answer. An answer goes to the leader and unblocks its task.
            SectionTitle {
                title: screen.copy("Waiting for you")
                count: screen.decisions.length > 0 ? screen.count(screen.decisions.length, "decision", "decisions") : ""
            }
            Panel {
                visible: screen.decisions.length === 0
                height: screen.px(56)
                Row {
                    x: screen.px(18)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: screen.px(10)
                    FaifoIcon { anchors.verticalCenter: parent.verticalCenter; name: "check"; box: screen.px(14); color: FaifoTheme.t.success }
                    Label {
                        text: screen.team && screen.team.planning
                            ? "Planning decisions appear in the Planning section above."
                            : screen.copy("Nothing waits for you. The leader asks here when a choice changes the product.")
                        color: FaifoTheme.t.textSecondary
                    }
                }
            }
            Repeater {
                model: screen.decisions
                Panel {
                    id: card
                    required property var modelData
                    readonly property var task: screen.tasks.find(t => t.id === modelData.task) || null
                    // Past this a choice is a sentence, not a button's label.
                    readonly property bool sentences: modelData.options.some(o => o.length > 28)
                    readonly property bool writing: screen.otherDecision === modelData.id
                    height: cardBody.implicitHeight + screen.px(32)
                    border.color: FaifoTheme.t.accentBorder
                    Column {
                        id: cardBody
                        x: screen.px(18)
                        y: screen.px(16)
                        width: parent.width - 2 * x
                        spacing: screen.px(6)
                        Label { width: parent.width; text: card.modelData.question; font.pixelSize: screen.px(15); font.weight: Font.Medium; wrapMode: Text.Wrap; elide: Text.ElideNone }
                        Label { width: parent.width; text: card.modelData.detail; color: FaifoTheme.t.textSecondary; wrapMode: Text.Wrap; elide: Text.ElideNone; lineHeight: 1.35 }
                        Item { width: 1; height: screen.px(2) }
                        // A choice written as a sentence is a row of its own: the whole sentence
                        // reads, and the card keeps its width. Short choices stay buttons.
                        Column {
                            visible: card.sentences
                            width: parent.width
                            spacing: screen.px(6)
                            Repeater {
                                model: card.sentences ? card.modelData.options : []
                                Basic.AbstractButton {
                                    id: choiceRow
                                    required property string modelData
                                    required property int index
                                    readonly property bool best: index === card.modelData.recommended
                                    width: parent.width
                                    height: choiceLine.implicitHeight + screen.px(20)
                                    hoverEnabled: true
                                    Accessible.name: modelData + (best ? screen.copy(", recommended") : "")
                                    onClicked: screen.decide(card.modelData, modelData)
                                    background: Rectangle {
                                        radius: screen.px(6)
                                        color: choiceRow.down ? FaifoTheme.t.surfaceInset
                                             : choiceRow.hovered ? FaifoTheme.t.surfaceHover
                                             : choiceRow.best ? FaifoTheme.t.accentSubtle : "transparent"
                                        border.color: choiceRow.visualFocus ? FaifoTheme.t.focusBorder
                                                    : choiceRow.best ? FaifoTheme.t.accentBorder : FaifoTheme.t.panelBorder
                                        border.width: choiceRow.visualFocus ? 2 : 1
                                    }
                                    contentItem: Item {
                                        RowLayout {
                                            id: choiceLine
                                            x: screen.px(14)
                                            width: parent.width - screen.px(26)
                                            anchors.verticalCenter: parent.verticalCenter
                                            spacing: screen.px(12)
                                            Label {
                                                Layout.fillWidth: true
                                                text: choiceRow.modelData
                                                wrapMode: Text.Wrap
                                                elide: Text.ElideNone
                                                lineHeight: 1.3
                                                font.weight: choiceRow.best ? Font.Medium : Font.Normal
                                            }
                                            FaifoBadge { visible: choiceRow.best; text: screen.copy("Recommended"); tone: FaifoTheme.BadgeTone.Accent }
                                            FaifoIcon { name: "chevron-right"; box: screen.px(14); color: FaifoTheme.t.textMuted }
                                        }
                                    }
                                }
                            }
                            // T-55: the last row is the user's own answer.
                            Basic.AbstractButton {
                                id: otherRow
                                objectName: "decisionOther"
                                visible: !card.writing
                                width: parent.width
                                height: otherLine.implicitHeight + screen.px(20)
                                hoverEnabled: true
                                Accessible.name: screen.copy("Write another answer")
                                onClicked: screen.openOther(card.modelData.id)
                                background: Rectangle {
                                    radius: screen.px(6)
                                    color: otherRow.down ? FaifoTheme.t.surfaceInset
                                         : otherRow.hovered ? FaifoTheme.t.surfaceHover : "transparent"
                                    border.color: otherRow.visualFocus ? FaifoTheme.t.focusBorder : FaifoTheme.t.panelBorder
                                    border.width: otherRow.visualFocus ? 2 : 1
                                }
                                contentItem: Item {
                                    RowLayout {
                                        id: otherLine
                                        x: screen.px(14)
                                        width: parent.width - screen.px(26)
                                        anchors.verticalCenter: parent.verticalCenter
                                        spacing: screen.px(12)
                                        Label { Layout.fillWidth: true; text: screen.copy("Other…"); lineHeight: 1.3 }
                                        FaifoIcon { name: "chevron-right"; box: screen.px(14); color: FaifoTheme.t.textMuted }
                                    }
                                }
                            }
                        }
                        Item { visible: card.sentences; width: 1; height: screen.px(2) }
                        // The choices, and beside them who asked and what the answer unblocks.
                        RowLayout {
                            width: parent.width
                            spacing: screen.px(8)
                            Repeater {
                                model: card.sentences ? [] : card.modelData.options
                                FaifoButton {
                                    required property string modelData
                                    required property int index
                                    text: modelData + (index === card.modelData.recommended ? screen.copy(" (Recommended)") : "")
                                    variant: index === card.modelData.recommended ? FaifoTheme.ButtonVariant.Primary : FaifoTheme.ButtonVariant.Secondary
                                    onClicked: screen.decide(card.modelData, modelData)
                                }
                            }
                            // T-55: the last choice is the user's own answer, written on the card.
                            FaifoButton {
                                objectName: "decisionOther"
                                visible: !card.sentences && !card.writing
                                text: screen.copy("Other…")
                                variant: FaifoTheme.ButtonVariant.Secondary
                                Accessible.name: screen.copy("Write another answer")
                                onClicked: screen.openOther(card.modelData.id)
                            }
                            Label {
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignRight
                                elide: Text.ElideLeft
                                text: card.modelData.id + " · " + (card.modelData.askedBy ? screen.reference(card.modelData.askedBy) : screen.copy("The team")) + " · " + screen.whenText(card.modelData.when)
                                      + (card.task ? " · " + (card.task.state === "blocked" ? screen.copy("Blocks ") : screen.copy("For ")) + card.task.id : "")
                                color: FaifoTheme.t.textMuted
                                font.pixelSize: screen.px(12)
                            }
                        }
                        // T-55: the written answer. Enter sends, Shift+Enter adds a line and Esc
                        // cancels (the desktop's keys); Send waits for words.
                        Column {
                            objectName: "decisionOtherBox"
                            visible: card.writing
                            width: parent.width
                            spacing: screen.px(8)
                            topPadding: screen.px(4)
                            FaifoTextArea {
                                id: otherField
                                objectName: "decisionOtherText"
                                width: parent.width
                                minimumLines: 2
                                maximumLines: 8
                                maxLength: 4000
                                placeholderText: screen.copy("Write your answer…")
                                Accessible.name: screen.copy("Your answer")
                                text: card.writing ? screen.otherText : ""
                                onTextChanged: if (card.writing) screen.otherText = text
                                Keys.onEscapePressed: screen.cancelOther()
                                onVisibleChanged: if (visible) focusInput()
                            }
                            Label {
                                objectName: "decisionOtherError"
                                visible: card.writing && screen.otherError !== ""
                                width: parent.width
                                text: screen.otherError
                                color: FaifoTheme.t.danger
                                wrapMode: Text.Wrap
                            }
                            RowLayout {
                                width: parent.width
                                spacing: screen.px(8)
                                Label {
                                    Layout.fillWidth: true
                                    text: screen.copy("Enter sends · Shift+Enter adds a line · Esc cancels")
                                    color: FaifoTheme.t.textMuted
                                    font.pixelSize: screen.px(12)
                                    elide: Text.ElideRight
                                }
                                FaifoButton {
                                    objectName: "decisionOtherCancel"
                                    text: screen.copy("Cancel")
                                    variant: FaifoTheme.ButtonVariant.Ghost
                                    onClicked: screen.cancelOther()
                                }
                                FaifoButton {
                                    objectName: "decisionOtherSend"
                                    text: screen.copy("Send")
                                    variant: FaifoTheme.ButtonVariant.Primary
                                    enabled: screen.otherText.trim() !== ""
                                    onClicked: screen.sendOther(card.modelData, screen.otherText)
                                }
                            }
                        }
                    }
                }
            }

            Item { width: 1; height: screen.px(4) }

            SectionTitle {
                title: screen.epicBoard ? screen.copy("Epics") : screen.copy("Tasks")
                count: screen.tasks.length > 0 ? screen.doneTasks + screen.copy(" of ") + screen.tasks.length + screen.copy(" done") : ""
                FaifoSegmentedControl {
                    visible: screen.tasks.length > 0
                    options: screen.filters.map(f => f === "" ? screen.copy("All ") + screen.tasks.length
                        : screen.states[f].label + " " + screen.tasks.filter(t => t.state === f).length)
                    currentIndex: screen.filters.indexOf(screen.filter)
                    onActivated: index => screen.filter = screen.filters[index]
                }
            }
            FaifoEmptyState {
                visible: screen.tasks.length === 0
                width: parent.width
                iconName: "view-list"
                title: screen.copy("No task yet")
                message: screen.team && screen.team.planning
                    ? "Implementation tasks appear here after the plan PR merges. New tasks wait for the owner to start them."
                    : screen.copy("The leader breaks the goal into tasks, writes what done means for each, then assigns them. Open the leader to start.")
                actionText: screen.copy("Open the leader")
                onActionTriggered: screen.openConversation(screen.leader.number)
            }
            Panel {
                visible: screen.tasks.length > 0
                height: taskList.implicitHeight
                Column {
                    id: taskList
                    width: parent.width
                    RowLayout {
                        x: screen.px(18)
                        width: parent.width - screen.px(36)
                        height: screen.px(34)
                        spacing: screen.px(16)
                        Label { Layout.fillWidth: true; text: screen.epicBoard ? screen.copy("Epic") : screen.copy("Task"); color: FaifoTheme.t.textMuted; font.pixelSize: screen.px(12) }
                        Label { Layout.preferredWidth: screen.px(52); text: screen.epicBoard ? screen.copy("Steps") : screen.copy("Criteria"); color: FaifoTheme.t.textMuted; font.pixelSize: screen.px(12) }
                        Label { Layout.preferredWidth: screen.px(104); text: screen.copy("Owner"); color: FaifoTheme.t.textMuted; font.pixelSize: screen.px(12) }
                        Label { visible: screen.wide; Layout.preferredWidth: screen.px(140); text: screen.copy("Lane"); color: FaifoTheme.t.textMuted; font.pixelSize: screen.px(12) }
                        Label { Layout.preferredWidth: screen.px(96); text: screen.copy("State"); color: FaifoTheme.t.textMuted; font.pixelSize: screen.px(12) }
                        Label { Layout.preferredWidth: screen.px(44); text: "PR"; color: FaifoTheme.t.textMuted; font.pixelSize: screen.px(12) }
                    }
                    FaifoEmptyState {
                        visible: screen.shownTasks.length === 0
                        width: parent.width
                        iconName: "filter"
                        title: screen.copy("No task is ") + (screen.filter ? screen.states[screen.filter].label.toLowerCase() : screen.copy("here"))
                        actionText: screen.copy("Show all tasks")
                        onActionTriggered: screen.filter = ""
                    }
                    Repeater {
                        model: screen.shownTasks
                        Basic.AbstractButton {
                            id: taskRow
                            required property var modelData
                            readonly property int met: modelData.criteria.filter(c => c.done).length
                            readonly property var now: EpicSamples.currentStep(modelData)
                            width: taskList.width
                            height: screen.px(screen.epicBoard ? 60 : 48)
                            hoverEnabled: true
                            Accessible.name: modelData.id + " " + modelData.title + ", " + screen.states[modelData.state].label
                                             + ", " + screen.reference(modelData.owner)
                            onClicked: screen.showTask(modelData.id)
                            background: Rectangle {
                                color: taskRow.hovered || taskRow.visualFocus ? FaifoTheme.t.surfaceHover : "transparent"
                                Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
                                Rectangle {
                                    visible: taskRow.visualFocus
                                    anchors.fill: parent
                                    anchors.margins: 1
                                    color: "transparent"
                                    border.color: FaifoTheme.t.focusBorder
                                    border.width: 2
                                    radius: screen.px(4)
                                }
                            }
                            contentItem: RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: screen.px(18)
                                anchors.rightMargin: screen.px(18)
                                spacing: screen.px(16)
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: screen.px(10)
                                    Mono { text: taskRow.modelData.id; Layout.preferredWidth: screen.px(28); Layout.alignment: screen.epicBoard ? Qt.AlignTop : Qt.AlignVCenter }
                                    Column {
                                        Layout.fillWidth: true
                                        spacing: screen.px(3)
                                        Label { width: parent.width; text: taskRow.modelData.title; font.pixelSize: screen.px(14) }
                                        // An epic's current step, so the board shows where its owner is.
                                        Label {
                                            visible: screen.epicBoard
                                            width: parent.width
                                            text: !taskRow.now ? screen.copy("Every step done")
                                                : screen.copy("Step ") + (taskRow.now.index + 1) + ": " + taskRow.now.step.text
                                                  + (taskRow.now.step.waits ? screen.copy(" · waits for ") + taskRow.now.step.waits : "")
                                            color: taskRow.now && taskRow.now.step.state === "blocked" ? FaifoTheme.t.warning : FaifoTheme.t.textMuted
                                            font.pixelSize: screen.px(12)
                                        }
                                    }
                                }
                                Label {
                                    Layout.preferredWidth: screen.px(52)
                                    text: screen.epicBoard
                                          ? EpicSamples.stepsDone(taskRow.modelData) + "/" + (taskRow.modelData.steps || []).length
                                          : taskRow.met + "/" + taskRow.modelData.criteria.length
                                    color: FaifoTheme.t.textSecondary
                                }
                                Mono {
                                    Layout.preferredWidth: screen.px(104)
                                    text: screen.reference(taskRow.modelData.owner)
                                    font.family: taskRow.modelData.owner ? FaifoTheme.monoFontFamily : FaifoTheme.fontFamily
                                    color: taskRow.modelData.owner ? FaifoTheme.t.textSecondary : FaifoTheme.t.textMuted
                                }
                                Label {
                                    visible: screen.wide
                                    Layout.preferredWidth: screen.px(140)
                                    text: taskRow.modelData.lane || screen.copy("Whole epic")
                                    color: FaifoTheme.t.textSecondary
                                }
                                Item {
                                    Layout.preferredWidth: screen.px(96)
                                    Layout.fillHeight: true
                                    FaifoBadge {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: screen.states[taskRow.modelData.state].label
                                        tone: screen.states[taskRow.modelData.state].tone
                                    }
                                }
                                Mono { Layout.preferredWidth: screen.px(44); text: taskRow.modelData.pr || "–" }
                            }
                        }
                    }
                }
            }

            Item { width: 1; height: screen.px(4); visible: screen.doneWorktrees.length > 0 || screen.removalOutcome !== null }

            // T-37: done tasks whose worktree is still on disk, each offered to the user.
            // T-62: it stays for the summary after "Remove all…" removed every one.
            SectionTitle {
                visible: screen.doneWorktrees.length > 0 || screen.removalOutcome !== null
                title: screen.copy("Worktrees of done tasks")
                count: screen.doneWorktrees.length > 0
                       ? screen.count(screen.doneWorktrees.length, "worktree", "worktrees") + screen.copy(" on disk")
                       : screen.copy("None left on disk")
                // T-62: one confirmation for every listed worktree.
                FaifoButton {
                    objectName: "teamDoneWorktreesRemoveAll"
                    visible: screen.doneWorktrees.length > 0
                    text: screen.copy("Remove all…")
                    iconName: "trash"
                    variant: FaifoTheme.ButtonVariant.Ghost
                    enabled: !screen.removingAll
                    onClicked: removeAllDialog.open()
                }
            }
            FaifoBanner {
                objectName: "teamDoneWorktreesSummary"
                width: parent.width
                visible: screen.removalOutcome !== null
                tone: screen.removalOutcome && Object.keys(screen.removalOutcome.kept).length > 0
                      ? FaifoTheme.BannerTone.Warning : FaifoTheme.BannerTone.Info
                title: screen.removalSummary(screen.removalOutcome)
            }
            Panel {
                objectName: "teamDoneWorktrees"
                visible: screen.doneWorktrees.length > 0
                height: doneWorktreeRows.height
                Column {
                    id: doneWorktreeRows
                    width: parent.width
                    Repeater {
                        model: screen.doneWorktrees
                        delegate: Item {
                            id: worktreeRow
                            required property var modelData
                            required property int index
                            width: doneWorktreeRows.width
                            height: screen.px(56)
                            Rectangle {
                                visible: worktreeRow.index > 0
                                width: parent.width; height: 1
                                color: FaifoTheme.t.panelBorder
                            }
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: screen.px(18)
                                anchors.rightMargin: screen.px(12)
                                spacing: screen.px(14)
                                Mono { Layout.preferredWidth: screen.px(36); text: worktreeRow.modelData.id }
                                Column {
                                    Layout.fillWidth: true
                                    spacing: screen.px(3)
                                    Label {
                                        width: parent.width
                                        text: (screen.tasks.find(t => t.id === worktreeRow.modelData.id) || { title: "" }).title
                                    }
                                    Mono {
                                        width: parent.width
                                        text: worktreeRow.modelData.path
                                        elide: Text.ElideMiddle
                                        color: FaifoTheme.t.textMuted
                                    }
                                    // T-62: why the last Remove all… kept it.
                                    Label {
                                        width: parent.width
                                        visible: text !== ""
                                        text: screen.removalOutcome ? (screen.removalOutcome.kept[worktreeRow.modelData.id] || "") : ""
                                        color: FaifoTheme.t.danger
                                        font.pixelSize: screen.px(12)
                                        elide: Text.ElideRight
                                    }
                                }
                                Label { text: worktreeRow.modelData.size; color: FaifoTheme.t.textSecondary }
                                FaifoButton {
                                    text: screen.copy("Remove…")
                                    iconName: "trash"
                                    variant: FaifoTheme.ButtonVariant.Ghost
                                    enabled: !screen.removingAll
                                    onClicked: screen.startRemoveWorktree(worktreeRow.modelData)
                                }
                            }
                        }
                    }
                }
            }

            Item { width: 1; height: screen.px(4) }

            SectionTitle {
                title: screen.copy("Members")
                count: screen.copy("1 leader · ") + screen.count(screen.developers, "developer", "developers")
                       + (screen.full ? screen.copy(" (the most a team has)") : "") + " · "
                       + screen.count(screen.reviewers, "reviewer", "reviewers")
            }
            Panel {
                height: memberList.implicitHeight
                Column {
                    id: memberList
                    width: parent.width
                    Repeater {
                        model: screen.members
                        Item {
                            id: memberRow
                            required property var modelData
                            required property int index
                            readonly property var status: screen.memberStates[modelData.state] || screen.memberStates.idle
                            width: memberList.width
                            height: screen.px(screen.releaseBoard ? 42 : 64)
                            Rectangle { visible: memberRow.index > 0; width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: screen.px(18)
                                anchors.rightMargin: screen.px(12)
                                spacing: screen.px(16)
                                Column {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: screen.px(150)
                                    Layout.preferredWidth: screen.px(screen.releaseBoard ? 252 : 190)
                                    spacing: screen.px(5)
                                    // A narrow page has no role column: the role sits beside the name.
                                    Row {
                                        width: parent.width
                                        spacing: screen.px(8)
                                        Label {
                                            width: Math.min(implicitWidth, parent.width - (nameRole.visible ? nameRole.width + parent.spacing : 0))
                                            text: memberRow.modelData.title
                                            font.pixelSize: screen.px(14)
                                            font.weight: Font.Medium
                                        }
                                        FaifoBadge {
                                            id: nameRole
                                            visible: !screen.wide
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: screen.roles[memberRow.modelData.role].label.split(" · ")[0]
                                            tone: screen.roles[memberRow.modelData.role].tone
                                        }
                                    }
                                    Row {
                                        width: parent.width
                                        spacing: screen.px(8)
                                        Mono { id: memberNumber; text: screen.reference(memberRow.modelData.number) }
                                        Label {
                                            width: parent.width - memberNumber.width - parent.spacing
                                            text: memberRow.modelData.provider
                                            color: FaifoTheme.t.textMuted
                                            font.pixelSize: screen.px(12)
                                        }
                                    }
                                }
                                Item {
                                    visible: screen.wide
                                    Layout.preferredWidth: screen.px(158)
                                    Layout.fillHeight: true
                                    FaifoBadge {
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: screen.roles[memberRow.modelData.role].label
                                        tone: screen.roles[memberRow.modelData.role].tone
                                    }
                                }
                                // A developer's lane; what a reviewer reviews now
                                // and its queue (T-23: each of two reviewers has its own).
                                Column {
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: screen.px(340)
                                    spacing: screen.px(5)
                                    Label {
                                        width: parent.width
                                        text: memberRow.modelData.role === "developer" ? memberRow.modelData.lane || screen.copy("No lane yet")
                                            : memberRow.modelData.role === "reviewer" ? screen.reviewingText(memberRow.modelData)
                                            : screen.copy("Assigns tasks, orders the merges")
                                        color: memberRow.modelData.role === "developer" ? FaifoTheme.t.textMain : FaifoTheme.t.textSecondary
                                    }
                                    Mono {
                                        objectName: "teamReviewerQueue"
                                        visible: memberRow.modelData.role === "reviewer"
                                        width: parent.width
                                        text: screen.queueText(memberRow.modelData)
                                        color: FaifoTheme.t.textMuted
                                        elide: Text.ElideRight
                                    }
                                }
                                Column {
                                    visible: screen.wide
                                    Layout.preferredWidth: screen.px(220)
                                    spacing: screen.px(5)
                                    Label { width: parent.width; text: memberRow.status.label; color: memberRow.status.color; font.weight: Font.Medium }
                                    Label { width: parent.width; text: memberRow.modelData.now; color: FaifoTheme.t.textMuted; font.pixelSize: screen.px(12) }
                                }
                                FaifoButton {
                                    text: screen.copy("Open")
                                    variant: FaifoTheme.ButtonVariant.Ghost
                                    Accessible.name: screen.copy("Open ") + screen.reference(memberRow.modelData.number)
                                    onClicked: screen.openConversation(memberRow.modelData.number)
                                }
                                FaifoIconButton {
                                    id: memberMore
                                    iconName: "more"
                                    text: screen.copy("Member actions")
                                    onClicked: {
                                        memberMenu.who = memberRow.modelData
                                        memberMenu.popup(memberMore, memberMore.width - memberMenu.width, memberMore.height + screen.px(4))
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Item { width: 1; height: screen.px(4); visible: updatesPanel.visible }

            // Task changes wake nobody. The leader reads them as one digest when its turn ends.
            SectionTitle {
                visible: updatesPanel.visible
                title: screen.copy("Updates")
                count: screen.copy("Since the leader's last turn")
            }
            Panel {
                id: updatesPanel
                visible: !!screen.team && screen.team.updates.length + screen.scheduledUpdates.length > 0
                height: updateList.implicitHeight
                Column {
                    id: updateList
                    width: parent.width
                    Repeater {
                        model: screen.team ? screen.scheduledUpdates.concat(screen.team.updates) : []
                        Item {
                            id: updateRow
                            required property var modelData
                            required property int index
                            // A report is a paragraph: three lines, and the rest on request.
                            property bool expanded: false
                            width: updateList.width
                            height: Math.max(screen.px(52), updateLine.implicitHeight + screen.px(22))
                            Rectangle { visible: updateRow.index > 0; width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
                            RowLayout {
                                id: updateLine
                                x: screen.px(18)
                                width: parent.width - screen.px(36)
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: screen.px(12)
                                FaifoIcon {
                                    Layout.alignment: Qt.AlignTop
                                    Layout.topMargin: screen.px(2)
                                    name: updateRow.modelData.icon
                                    box: screen.px(14)
                                    color: updateRow.modelData.warning ? FaifoTheme.t.warning : FaifoTheme.t.textSecondary
                                }
                                Column {
                                    Layout.fillWidth: true
                                    spacing: screen.px(4)
                                    Label {
                                        id: updateText
                                        width: parent.width
                                        text: updateRow.modelData.text
                                        wrapMode: Text.Wrap
                                        lineHeight: 1.3
                                        maximumLineCount: updateRow.expanded ? 1000 : 3
                                    }
                                    Row {
                                        width: parent.width
                                        spacing: screen.px(10)
                                        Label {
                                            width: Math.min(implicitWidth, parent.width - (updateMore.visible ? updateMore.width + parent.spacing : 0))
                                            text: updateRow.modelData.detail
                                            color: FaifoTheme.t.textMuted
                                            font.pixelSize: screen.px(12)
                                            elide: Text.ElideMiddle
                                        }
                                        Basic.AbstractButton {
                                            id: updateMore
                                            visible: updateText.truncated || updateRow.expanded
                                            text: updateRow.expanded ? screen.copy("Show less") : screen.copy("Show more")
                                            Accessible.name: text
                                            onClicked: updateRow.expanded = !updateRow.expanded
                                            contentItem: Label {
                                                text: updateMore.text
                                                color: FaifoTheme.t.accentText
                                                font.pixelSize: screen.px(12)
                                                font.weight: Font.Medium
                                                font.underline: updateMore.hovered || updateMore.visualFocus
                                            }
                                            hoverEnabled: true
                                            padding: 0
                                        }
                                    }
                                }
                                Label {
                                    Layout.alignment: Qt.AlignTop
                                    text: screen.whenText(updateRow.modelData.when)
                                    color: FaifoTheme.t.textMuted
                                    font.pixelSize: screen.px(12)
                                }
                            }
                        }
                    }
                }
            }
            Row {
                visible: updatesPanel.visible && !screen.releaseBoard
                spacing: screen.px(8)
                FaifoIcon { anchors.verticalCenter: parent.verticalCenter; name: "info"; box: screen.px(13); color: FaifoTheme.t.textMuted }
                Label { text: screen.copy("These woke nobody. The leader gets them as one digest when its turn ends."); color: FaifoTheme.t.textMuted; font.pixelSize: screen.px(12) }
            }
        }
    }

    Rectangle {
        anchors.right: teamDetails.left
        height: parent.height
        width: 1
        visible: teamDetails.visible
        color: FaifoTheme.t.panelBorder
    }

    DetailsPane {
        id: teamDetails
        objectName: "teamDetailsPane"
        anchors.right: parent.right
        width: Math.floor(parent.width * 0.4)
        height: parent.height
        visible: !!screen.team && screen.pullRequestsOpen && tab === "pullRequests"
        window: screen.window
        session: screen.pullRequestSession
        pullRequestsOnly: true
        pullRequestTeam: screen.pullRequestTeamId
        pullRequestScope: screen.team ? "Team · " + screen.team.name : ""
        onCloseRequested: screen.pullRequestsOpen = false
    }

    FaifoMenu {
        id: teamMenu
        FaifoMenuItem {
            text: screen.copy("Add member…")
            description: screen.full ? screen.copy("A team has at most ") + Fixtures.mostDevelopers + screen.copy(" developers") : ""
            iconName: "plus"
            enabled: !screen.full
            onTriggered: addMemberDialog.open()
        }
        FaifoMenuItem { text: screen.copy("New team…"); iconName: "bot"; onTriggered: screen.startNewTeam(screen.team.repository) }
        FaifoMenuItem {
            text: screen.team && screen.team.paused ? screen.copy("Resume automatic turns") : screen.copy("Pause automatic turns")
            description: screen.copy("Members finish their turn, then wait for you")
            iconName: screen.team && screen.team.paused ? "resume" : "pause-circle"
            onTriggered: {
                const paused = !screen.team.paused
                screen.change({ paused: paused })
                screen.window.notify(paused ? screen.copy("Paused ") + screen.team.name : screen.copy("Resumed ") + screen.team.name)
            }
        }
        FaifoMenuItem {
            text: screen.copy("Automatic turns…")
            description: screen.automaticTurns + screen.copy(" of ") + screen.turnBudget + screen.copy(" used")
            iconName: "clock"
            onTriggered: turnBudgetDialog.open()
        }
        FaifoMenuItem {
            text: screen.copy("Review…")
            description: screen.reviewText(screen.reviewRounds, screen.reviewPlace)
            iconName: "eye"
            onTriggered: reviewDialog.open()
        }
        FaifoMenuItem {
            objectName: "teamContextMenuItem"
            text: screen.copy("Context…")
            description: Context.summary(screen.copy, screen.contextLimits, screen.reviewers)
            iconName: "layers"
            onTriggered: contextDialog.open()
        }
        FaifoMenuItem {
            readonly property bool mine: !!screen.team && screen.team.merges === "user"
            text: mine ? screen.copy("Let the leader merge tasks") : screen.copy("Merge tasks myself")
            description: mine ? screen.copy("Once the reviewer passes a task") : screen.copy("Each reviewed task waits for you")
            iconName: "pull-request"
            onTriggered: {
                screen.change({ merges: mine ? "leader" : "user" })
                screen.window.notify(mine ? screen.copy("The leader merges reviewed tasks") : screen.copy("Reviewed tasks wait for you to merge"))
            }
        }
        // T-56 (ADR 0125): the language the team page, its updates and decisions use.
        FaifoMenuItem {
            text: "English"
            description: screen.teamLanguage === "en" ? screen.copy("The team works in it") : ""
            iconName: screen.teamLanguage === "en" ? "check" : ""
            onTriggered: if (screen.teamLanguage !== "en") {
                screen.change({ language: "en" })
                screen.window.notify(screen.copy("The team now works in English"))
            }
        }
        FaifoMenuItem {
            text: "Tiếng Việt"
            description: screen.teamLanguage === "vi" ? screen.copy("The team works in it") : ""
            iconName: screen.teamLanguage === "vi" ? "check" : ""
            onTriggered: if (screen.teamLanguage !== "vi") {
                screen.change({ language: "vi" })
                screen.window.notify(screen.copy("The team now works in Tiếng Việt"))
            }
        }
        FaifoMenuSeparator {}
        FaifoMenuItem { text: "Reopen Planning"; visible: !!screen.team && !screen.team.planning; onTriggered: screen.reopenPlanning() }
        FaifoMenuItem { text: screen.copy("Delete team…"); iconName: "trash"; danger: true; onTriggered: disbandDialog.open() }
    }

    FaifoMenu {
        id: memberMenu
        property var who: null
        FaifoMenuItem { text: screen.copy("Open conversation"); iconName: "chat"; onTriggered: screen.openConversation(memberMenu.who.number) }
        FaifoMenuSeparator {}
        FaifoMenuItem {
            text: screen.copy("Remove from team…")
            description: screen.keeps(memberMenu.who)
            iconName: "trash"
            danger: true
            enabled: !!memberMenu.who && screen.keeps(memberMenu.who) === ""
            onTriggered: { removeDialog.who = memberMenu.who; removeDialog.open() }
        }
    }

    // Removing a member keeps its conversation; the tasks it owned go back to the leader to assign.
    FaifoDialog {
        id: removeDialog
        property var who: null
        readonly property var owned: who ? screen.tasks.filter(t => t.owner === who.number && t.state !== "done") : []
        title: screen.copy("Remove ") + (who ? screen.reference(who.number) : "") + screen.copy(" from ") + (screen.team ? screen.team.name : "") + "?"
        // FaifoDialog lays its body out; a column gives the text its width.
        Column {
            width: removeDialog.availableWidth
            Label {
                width: parent.width
                text: (removeDialog.who ? "“" + removeDialog.who.title + screen.copy("” stays as a conversation of the repository, with its worktree and branch. ") : "")
                      + (removeDialog.owned.length > 0
                         ? screen.count(removeDialog.owned.length, screen.copy("open task"), screen.copy("open tasks")) + " ("
                           + removeDialog.owned.map(t => t.id).join(", ") + screen.copy(") become unassigned for the leader to assign again.")
                         : screen.copy("It owns no open task."))
                color: FaifoTheme.t.textSecondary
                wrapMode: Text.Wrap
                elide: Text.ElideNone
                lineHeight: 1.4
            }
        }
        actions: [
            FaifoButton { text: screen.copy("Cancel"); variant: FaifoTheme.ButtonVariant.Ghost; onClicked: removeDialog.reject() },
            FaifoButton {
                text: screen.copy("Remove")
                variant: FaifoTheme.ButtonVariant.Danger
                onClicked: {
                    const number = removeDialog.who.number
                    removeDialog.accept()
                    screen.removeMember(number)
                }
            }
        ]
    }

    // T-37: a done task's worktree goes only when the user confirms it here. The daemon refuses
    // in words what it will not remove, and a refusal changes nothing.
    FaifoDialog {
        id: removeWorktreeDialog
        objectName: "removeWorktreeDialog"
        property var entry: null
        property string refusal: ""
        // Said after a removal: a conversation that could not be moved out of the folder.
        property string note: ""
        title: screen.copy("Remove the worktree of ") + (entry ? entry.id : "") + "?"
        Column {
            width: removeWorktreeDialog.availableWidth
            spacing: screen.px(10)
            Label {
                width: parent.width
                text: removeWorktreeDialog.entry
                      ? screen.copy("Its folder is deleted from disk, freeing ") + removeWorktreeDialog.entry.size + screen.copy(". The task's branch and its commits stay.")
                      : ""
                color: FaifoTheme.t.textSecondary
                wrapMode: Text.Wrap
                elide: Text.ElideNone
                lineHeight: 1.4
            }
            Mono {
                width: parent.width
                text: removeWorktreeDialog.entry ? removeWorktreeDialog.entry.path : ""
                wrapMode: Text.WrapAnywhere
                elide: Text.ElideNone
            }
            Label {
                width: parent.width
                text: screen.copy("FaifoCode runs git worktree remove, without force, and then git worktree prune from the repository's main checkout. It refuses a worktree with uncommitted or untracked changes or with commits on no remote branch, the main checkout, and the folder of a conversation that is running or waits for you. An idle conversation in the folder moves to the main checkout.")
                color: FaifoTheme.t.textMuted
                font.pixelSize: screen.px(12)
                wrapMode: Text.Wrap
                elide: Text.ElideNone
                lineHeight: 1.4
            }
            FaifoBanner {
                objectName: "removeWorktreeRefusal"
                width: parent.width
                visible: removeWorktreeDialog.refusal !== ""
                tone: FaifoTheme.BannerTone.Danger
                title: screen.copy("Not removed")
                message: removeWorktreeDialog.refusal
            }
            FaifoBanner {
                objectName: "removeWorktreeNote"
                width: parent.width
                visible: removeWorktreeDialog.note !== ""
                tone: FaifoTheme.BannerTone.Warning
                title: screen.copy("Removed, but a conversation stayed")
                message: removeWorktreeDialog.note
            }
        }
        actions: [
            FaifoButton { text: removeWorktreeDialog.note !== "" ? screen.copy("Close") : screen.copy("Cancel"); variant: FaifoTheme.ButtonVariant.Ghost; onClicked: removeWorktreeDialog.reject() },
            FaifoButton {
                text: screen.copy("Remove worktree")
                visible: removeWorktreeDialog.note === ""
                variant: FaifoTheme.ButtonVariant.Danger
                enabled: removeWorktreeDialog.refusal === ""
                onClicked: {
                    const id = removeWorktreeDialog.entry.id
                    removeWorktreeDialog.accept()
                    if (screen.removeWorktree(id))
                        screen.window.notify(screen.copy("Removed the worktree of ") + id)
                }
            }
        ]
    }

    // T-62: Remove all… names how many worktrees and their size; nothing goes before Remove.
    FaifoDialog {
        id: removeAllDialog
        objectName: "removeAllWorktreesDialog"
        readonly property int total: screen.doneWorktrees.length
        title: screen.copy("Remove ") + screen.count(total, "worktree", "worktrees") + "?"
        Column {
            width: removeAllDialog.availableWidth
            spacing: screen.px(10)
            Label {
                width: parent.width
                text: screen.copy("The folders of ") + screen.doneWorktrees.map(w => w.id).join(", ") + screen.copy(" are deleted from disk, freeing ")
                      + screen.totalSize(screen.doneWorktrees) + screen.copy(" in total. The tasks' branches and their commits stay.")
                color: FaifoTheme.t.textSecondary
                wrapMode: Text.Wrap
                elide: Text.ElideNone
                lineHeight: 1.4
            }
            Label {
                width: parent.width
                text: screen.copy("Each one goes through the same checks as Remove…, one after another: a worktree with uncommitted or untracked changes, with commits on no remote branch, or the folder of a conversation that is running or waits for you is kept with the reason, and the others are still removed.")
                color: FaifoTheme.t.textMuted
                font.pixelSize: screen.px(12)
                wrapMode: Text.Wrap
                elide: Text.ElideNone
                lineHeight: 1.4
            }
        }
        actions: [
            FaifoButton { text: screen.copy("Cancel"); variant: FaifoTheme.ButtonVariant.Ghost; onClicked: removeAllDialog.reject() },
            FaifoButton {
                text: removeAllDialog.total === 1 ? screen.copy("Remove worktree") : screen.copy("Remove ") + removeAllDialog.total + screen.copy(" worktrees")
                variant: FaifoTheme.ButtonVariant.Danger
                onClicked: {
                    removeAllDialog.accept()
                    const outcome = screen.removeAllWorktrees({})
                    screen.window.notify(screen.removalSummary(outcome))
                }
            }
        ]
    }

    FaifoDialog {
        id: taskDialog
        readonly property var task: screen.openTask || ({ id: "", title: "", criteria: [], history: [], state: "todo" })
        readonly property var owner: screen.member(task.owner)
        readonly property var reviewer: screen.members.find(m => m.role === "reviewer" && (m.reviews || []).includes(task.lane)) || null
        title: task.id + " · " + task.title
        // A task carries a description to read, so its dialog is wider than a form's.
        width: parent ? Math.min(screen.px(768), parent.width - 2 * recipe.margin) : screen.px(768)
        // The facts start close under the header's badges.
        topPadding: screen.px(14)
        // The description shows this much until the user asks for all of it.
        property bool wholeDescription: false
        onOpened: wholeDescription = false
        // The kit's dialog header with the task's state, lane and decision under the title. The kit
        // has no slot for this yet; the mock draws the same header itself.
        header: Item {
            // Tighter than the kit's header: the badges already add a row under the title.
            readonly property real paddingBlock: screen.px(10)
            implicitHeight: taskHeader.implicitHeight + 2 * paddingBlock + 1
            RowLayout {
                id: taskHeader
                anchors.fill: parent
                anchors.leftMargin: taskDialog.recipe.paddingInline
                anchors.rightMargin: taskDialog.recipe.paddingInline
                anchors.topMargin: parent.paddingBlock
                anchors.bottomMargin: parent.paddingBlock + 1
                spacing: taskDialog.recipe.footerGap
                Column {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    spacing: screen.px(10)
                    Text {
                        width: parent.width
                        text: taskDialog.title
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: taskDialog.recipe.title
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: taskDialog.recipe.titlePixels
                        font.weight: taskDialog.recipe.titleWeight
                        Accessible.role: Accessible.Heading
                    }
                    Flow {
                        width: parent.width
                        spacing: screen.px(8)
                        FaifoBadge { text: screen.states[taskDialog.task.state].label; tone: screen.states[taskDialog.task.state].tone }
                        FaifoBadge { text: taskDialog.task.lane || screen.copy("Whole epic") }
                        FaifoBadge { visible: !!taskDialog.task.decision; text: screen.copy("Waits for ") + taskDialog.task.decision; tone: FaifoTheme.BadgeTone.Warning }
                    }
                }
                FaifoIconButton {
                    Layout.alignment: Qt.AlignTop
                    text: screen.copy("Close")
                    iconName: "close"
                    showToolTip: false
                    onClicked: taskDialog.reject()
                }
            }
            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: taskDialog.recipe.divider
            }
        }
        DialogBody {
            GridLayout {
                width: parent.width
                columns: 3
                columnSpacing: screen.px(16)
                rowSpacing: screen.px(14)
                Fact { label: screen.copy("Owner"); value: taskDialog.task.owner ? screen.reference(taskDialog.task.owner) : screen.copy("Unassigned"); mono: !!taskDialog.task.owner }
                Fact { label: screen.copy("Reviewer"); value: taskDialog.reviewer ? screen.reference(taskDialog.reviewer.number) : ""; mono: true }
                Fact { label: screen.copy("Pull request"); value: taskDialog.task.pr || ""; mono: true }
                Fact { label: screen.copy("Branch"); value: taskDialog.task.branch || ""; mono: true }
                Fact { label: screen.copy("Worktree"); value: taskDialog.task.worktree || ""; mono: true }
                Fact { label: screen.copy("Depends on"); value: taskDialog.task.dependsOn || ""; mono: true }
            }
            // An epic kept apart from the others says why; the leader gives the reason when it creates it.
            FaifoBanner {
                visible: !!taskDialog.task.splitReason
                width: parent.width
                tone: FaifoTheme.BannerTone.Info
                title: screen.copy("A separate epic")
                message: taskDialog.task.splitReason || ""
            }
            Rectangle { visible: descriptionBlock.visible; width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
            // What the leader wrote for the owner, as Markdown. A long one is cut with a fade.
            Column {
                id: descriptionBlock
                readonly property bool cut: descriptionText.implicitHeight > screen.px(168)
                visible: !!taskDialog.task.description
                width: parent.width
                spacing: screen.px(8)
                Label { text: screen.copy("Description"); font.pixelSize: screen.px(14); font.weight: Font.Medium }
                Item {
                    width: parent.width
                    height: descriptionBlock.cut && !taskDialog.wholeDescription ? screen.px(150) : descriptionText.implicitHeight
                    clip: true
                    MarkdownView {
                        id: descriptionText
                        width: parent.width
                        window: screen.window
                        markdown: taskDialog.task.description || ""
                    }
                    Rectangle {
                        visible: descriptionBlock.cut && !taskDialog.wholeDescription
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: screen.px(48)
                        gradient: Gradient {
                            GradientStop { position: 0; color: Qt.alpha(FaifoTheme.t.panelBg, 0) }
                            GradientStop { position: 1; color: FaifoTheme.t.panelBg }
                        }
                    }
                }
                FaifoButton {
                    visible: descriptionBlock.cut
                    text: taskDialog.wholeDescription ? screen.copy("Show less") : screen.copy("Show all")
                    variant: FaifoTheme.ButtonVariant.Ghost
                    controlSize: FaifoTheme.ControlSize.Small
                    onClicked: taskDialog.wholeDescription = !taskDialog.wholeDescription
                }
            }
            Rectangle { visible: epicSteps.visible; width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
            EpicSteps {
                id: epicSteps
                visible: (taskDialog.task.steps || []).length > 0
                width: parent.width
                task: taskDialog.task
                language: screen.teamLanguage
            }
            // An epic shows its criteria under each step instead.
            Rectangle { visible: !epicSteps.visible; width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
            Column {
                visible: !epicSteps.visible
                width: parent.width
                spacing: screen.px(10)
                Row {
                    spacing: screen.px(8)
                    Label { text: screen.copy("Acceptance criteria"); font.pixelSize: screen.px(14); font.weight: Font.Medium }
                    Label {
                        anchors.verticalCenter: parent.verticalCenter
                        text: taskDialog.task.criteria.filter(c => c.done).length + screen.copy(" of ") + taskDialog.task.criteria.length + screen.copy(" met")
                        color: FaifoTheme.t.textSecondary
                    }
                }
                Repeater {
                    model: taskDialog.task.criteria
                    RowLayout {
                        required property var modelData
                        width: parent.width
                        spacing: screen.px(10)
                        FaifoIcon {
                            Layout.alignment: Qt.AlignTop
                            Layout.topMargin: screen.px(2)
                            name: modelData.done ? "check" : "circle"
                            box: screen.px(14)
                            color: modelData.done ? FaifoTheme.t.success : FaifoTheme.t.textMuted
                            Accessible.name: modelData.done ? screen.copy("Met") : screen.copy("Not met yet")
                        }
                        Label { Layout.fillWidth: true; text: modelData.text; wrapMode: Text.Wrap; elide: Text.ElideNone; lineHeight: 1.3 }
                    }
                }
                Row {
                    spacing: screen.px(8)
                    FaifoIcon { y: screen.px(2); name: "lock"; box: screen.px(13); color: FaifoTheme.t.textMuted }
                    Label {
                        width: parent.parent.width - screen.px(21)
                        text: taskDialog.task.criteriaNote || screen.copy("Only the leader changes these. The reviewer checks the pull request against them.")
                        color: FaifoTheme.t.textMuted
                        font.pixelSize: screen.px(12)
                        wrapMode: Text.Wrap
                        elide: Text.ElideNone
                    }
                }
            }
            Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
            Column {
                width: parent.width
                spacing: screen.px(8)
                Label { text: screen.copy("History"); font.pixelSize: screen.px(14); font.weight: Font.Medium }
                Repeater {
                    model: taskDialog.task.history
                    RowLayout {
                        required property var modelData
                        width: parent.width
                        spacing: screen.px(12)
                        Label { Layout.preferredWidth: screen.px(104); Layout.alignment: Qt.AlignTop; text: screen.whenText(modelData.when); color: FaifoTheme.t.textMuted; font.pixelSize: screen.px(12) }
                        Label { Layout.fillWidth: true; text: modelData.text; color: FaifoTheme.t.textSecondary; wrapMode: Text.Wrap; elide: Text.ElideNone }
                    }
                }
            }
        }
        actions: [
            FaifoButton {
                visible: taskDialog.task.state !== "done" && !(screen.team && screen.team.planning)
                text: taskDialog.task.owner ? screen.copy("Hand over…") : screen.copy("Assign…")
                variant: FaifoTheme.ButtonVariant.Ghost
                onClicked: { const task = taskDialog.task; taskDialog.accept(); screen.startHandover(task) }
            },
            FaifoButton {
                visible: !!taskDialog.task.plan
                text: "Open linked plan · v" + (taskDialog.task.plan ? taskDialog.task.plan.revision : "")
                onClicked: {
                    const link = taskDialog.task.plan
                    const plan = (screen.team.mergedPlans || []).find(p => p.path === link.path && p.revision === link.revision)
                    if (plan) {
                        taskDialog.accept()
                        screen.window.openPlanningDocument(plan.path)
                    } else {
                        screen.window.notify("This plan revision is unavailable in the fixture.")
                    }
                }
            },
            FaifoButton {
                visible: !!taskDialog.task.owner
                text: screen.copy("Open the owner")
                onClicked: { const owner = taskDialog.task.owner; taskDialog.accept(); screen.openConversation(owner) }
            },
            FaifoButton { text: screen.copy("Close"); variant: FaifoTheme.ButtonVariant.Primary; onClicked: taskDialog.accept() }
        ]
    }

    // A handover changes the owner; the new one receives everything the task carries.
    FaifoDialog {
        id: handoverDialog
        readonly property var task: screen.handover || ({ id: "", title: "", owner: "", lane: "" })
        readonly property var candidates: screen.members.filter(m => m.role !== "reviewer" && m.number !== task.owner)
        title: (task.owner ? screen.copy("Hand over ") : screen.copy("Assign ")) + task.id
        Column {
            width: handoverDialog.availableWidth
            spacing: screen.px(14)
            Label { width: parent.width; text: handoverDialog.task.title; font.pixelSize: screen.px(14); font.weight: Font.Medium; wrapMode: Text.Wrap; elide: Text.ElideNone }
            FaifoFieldRow {
                width: parent.width
                label: screen.copy("New owner")
                help: handoverDialog.task.owner
                    ? screen.copy("Gets the task's history, pull request, branch, worktree and the decisions made for it. ")
                      + screen.reference(handoverDialog.task.owner) + screen.copy(" can no longer write to the worktree.")
                    : screen.copy("Gets the acceptance criteria and a new worktree for the task.")
                FaifoSelect {
                    id: newOwner
                    width: parent.width
                    model: handoverDialog.candidates.map(m => "@agent/" + m.number + " · " + m.title
                                                              + (m.lane ? " · " + m.lane : ""))
                }
            }
            FaifoBanner {
                readonly property var chosen: handoverDialog.candidates[newOwner.currentIndex] || null
                visible: !!chosen && chosen.role === "developer" && chosen.lane !== handoverDialog.task.lane
                         && handoverDialog.task.lane !== ""
                width: parent.width
                tone: FaifoTheme.BannerTone.Warning
                title: screen.copy("Another lane")
                message: chosen ? screen.copy("This task is in ") + handoverDialog.task.lane + "; " + screen.reference(chosen.number)
                                  + screen.copy(" owns ") + chosen.lane + screen.copy(". Its edits here will be flagged.") : ""
            }
        }
        actions: [
            FaifoButton { text: screen.copy("Cancel"); variant: FaifoTheme.ButtonVariant.Ghost; onClicked: handoverDialog.reject() },
            FaifoButton {
                text: handoverDialog.task.owner ? screen.copy("Hand over") : screen.copy("Assign")
                variant: FaifoTheme.ButtonVariant.Primary
                enabled: handoverDialog.candidates.length > 0
                onClicked: {
                    const next = handoverDialog.candidates[newOwner.currentIndex]
                    const task = handoverDialog.task
                    screen.changeTask(task.id, { owner: next.number },
                        task.owner ? screen.copy("You handed the task over from ") + screen.reference(task.owner) + screen.copy(" to ") + screen.reference(next.number)
                                   : screen.copy("You assigned ") + screen.reference(next.number))
                    handoverDialog.accept()
                    screen.window.notify(task.id + screen.copy(" now belongs to ") + screen.reference(next.number))
                }
            }
        ]
    }

    // One more developer, as a new conversation. A conversation that exists joins from the
    // sidebar instead: dragged onto the team's folder, or from its own menu.
    FaifoDialog {
        id: addMemberDialog
        // The new conversation's agent, chosen in the app's own Model & context dialog.
        property string agentProvider: "codex"
        property string agentModel: Fixtures.providerModels.codex[0].name
        property string agentEffort: "Medium"
        readonly property string agentLabel: {
            const entry = Fixtures.providers.find(p => p.id === agentProvider)
            return entry ? entry.label : agentProvider
        }
        property bool tried: false
        // T-23: "developer", or "reviewer" while the team has one reviewer.
        property string role: "developer"
        readonly property bool reviewer: role === "reviewer"
        readonly property bool reviewerOpen: screen.reviewers < Fixtures.mostReviewers
        function chooseRole(next) {
            role = next
            agentProvider = next === "reviewer" ? "claude" : "codex"
            agentModel = Fixtures.providerModels[agentProvider][0].name
            agentEffort = next === "reviewer" ? "High" : "Medium"
        }
        title: screen.copy("Add a member to ") + (screen.team ? screen.team.name : "")
        onOpened: {
            tried = false
            laneName.text = ""
            memberName.text = ""
        }
        onClosed: chooseRole("developer")
        DialogBody {
            FaifoFieldRow {
                width: parent.width
                label: screen.copy("Role")
                help: addMemberDialog.reviewerOpen
                      ? screen.copy("A second reviewer shortens the queue: each task in review goes to one of the two.")
                      : screen.copy("The team has two reviewers, the most a team has.")
                Row {
                    width: parent.width
                    spacing: screen.px(6)
                    FaifoChoice {
                        objectName: "addMemberDeveloper"
                        width: (parent.width - parent.spacing) / 2
                        kind: FaifoTheme.ToggleKind.Radio
                        checked: !addMemberDialog.reviewer
                        text: screen.copy("Developer")
                        onToggled: if (checked) addMemberDialog.chooseRole("developer")
                    }
                    FaifoChoice {
                        objectName: "addMemberReviewer"
                        width: (parent.width - parent.spacing) / 2
                        kind: FaifoTheme.ToggleKind.Radio
                        enabled: addMemberDialog.reviewerOpen
                        checked: addMemberDialog.reviewer
                        text: screen.copy("Reviewer")
                        onToggled: if (checked) addMemberDialog.chooseRole("reviewer")
                    }
                }
            }
            FaifoFieldRow {
                visible: !addMemberDialog.reviewer
                width: parent.width
                label: screen.copy("Lane")
                help: screen.copy("A short name for this developer's part of the work.")
                error: addMemberDialog.tried && laneName.text.trim() === "" ? screen.copy("Name the lane.") : ""
                FaifoTextField { id: laneName; width: parent.width; placeholderText: screen.copy("Onboarding"); invalid: addMemberDialog.tried && text.trim() === "" }
            }
            FaifoFieldRow {
                width: parent.width
                label: screen.copy("Agent")
                help: addMemberDialog.reviewer ? screen.copy("A reviewer runs on Claude, which keeps a review read-only. Codex can review only with Full access.")
                                               : screen.copy("The new conversation's provider, model and effort.")
                FaifoButton {
                    width: parent.width
                    text: addMemberDialog.agentLabel + " · " + addMemberDialog.agentModel + " · " + addMemberDialog.agentEffort + "  ▾"
                    Accessible.name: screen.copy("Choose model and reasoning effort")
                    onClicked: { memberAgentDialog.target = ""; memberAgentDialog.open() }
                }
            }
            FaifoFieldRow {
                width: parent.width
                label: screen.copy("Name")
                help: screen.copy("How the conversation shows in the team's folder. Its role is a tag beside it.")
                error: addMemberDialog.tried && !addMemberDialog.reviewer && memberName.text.trim() === "" ? screen.copy("Name the conversation.") : ""
                FaifoTextField {
                    id: memberName
                    width: parent.width
                    placeholderText: addMemberDialog.reviewer ? screen.copy("Reviewer ") + (screen.reviewers + 1)
                                                              : laneName.text.trim() || screen.copy("Onboarding")
                    invalid: addMemberDialog.tried && !addMemberDialog.reviewer && text.trim() === ""
                }
            }
            FaifoBanner {
                visible: !addMemberDialog.reviewer && screen.developers >= 3 && screen.reviewers < Fixtures.mostReviewers
                width: parent.width
                tone: FaifoTheme.BannerTone.Info
                title: screen.developers === 3 ? screen.copy("A fourth developer") : screen.copy("Reviews already queue")
                message: screen.copy("The team's one reviewer keeps up with two or three developers. Past that, reviews queue; a second reviewer shortens the queue.")
            }
        }
        actions: [
            FaifoButton { text: screen.copy("Cancel"); variant: FaifoTheme.ButtonVariant.Ghost; onClicked: addMemberDialog.reject() },
            FaifoButton {
                text: screen.copy("Add")
                variant: FaifoTheme.ButtonVariant.Primary
                onClicked: {
                    addMemberDialog.tried = true
                    if (addMemberDialog.reviewer) {
                        addMemberDialog.accept()
                        screen.addReviewer({ id: addMemberDialog.agentProvider, label: addMemberDialog.agentLabel,
                                             model: addMemberDialog.agentModel, effort: addMemberDialog.agentEffort },
                                           memberName.text.trim())
                        return
                    }
                    const name = memberName.text.trim()
                    const lane = laneName.text.trim()
                    if (name === "" || lane === "")
                        return
                    addMemberDialog.accept()
                    screen.addDeveloper(name, lane,
                                        { id: addMemberDialog.agentProvider, label: addMemberDialog.agentLabel,
                                          model: addMemberDialog.agentModel, effort: addMemberDialog.agentEffort })
                }
            }
        ]
    }

    // The app's own picker, as the composer opens it: provider, model, effort, auto-compact.
    ModelContextDialog {
        id: memberAgentDialog
        parent: Basic.Overlay.overlay
        window: screen.window
        // "" is Add a member's one conversation; a role is that role's row in New team.
        property string target
        readonly property var planned: target !== "" ? newTeamDialog.plan[target] : null
        provider: planned ? planned.provider : addMemberDialog.agentProvider
        model: planned ? planned.model : addMemberDialog.agentModel
        effort: planned ? planned.effort : addMemberDialog.agentEffort
        // Claude keeps a review read-only (ADR 0067). Codex reviews only when the team starts
        // members with Full access (faifocode#295); the mock's team does not, so Claude only.
        onlyProvider: target === "reviewer" || (target === "" && addMemberDialog.reviewer) ? "claude" : ""
        onlyReason: screen.copy("The reviewer runs on Claude, which keeps a review read-only. Codex can review only with Full access.")
        onChosen: (provider, model, effort) => {
            if (target !== "") {
                newTeamDialog.plan = newTeamDialog.withRole(target, { provider: provider, model: model, effort: effort })
                return
            }
            addMemberDialog.agentProvider = provider
            addMemberDialog.agentModel = model
            addMemberDialog.agentEffort = effort
        }
    }

    FaifoDialog {
        id: newTeamDialog
        property bool tried: false
        // The repository whose folder the team joins.
        property string repository: Fixtures.repositories[0].name
        // The members Create starts: how many of each role, and the agent every one of them uses.
        readonly property var defaults: ({
            leader: { count: 1, provider: "claude", model: "Opus 5.5", effort: "High" },
            developer: { count: 2, provider: "codex", model: "GPT-5.6 Luna", effort: "Medium" },
            reviewer: { count: 1, provider: "claude", model: "Opus 5.5", effort: "High" } })
        property var plan: defaults
        // Who merges a reviewed task into the integration branch: "leader" or "user".
        property string merges: "leader"
        // T-56 (ADR 0125): the team's language follows the goal's letters until it is picked.
        property bool languagePicked: false
        readonly property var roles: [
            { role: "leader", label: screen.copy("Leader") },
            { role: "developer", label: screen.copy("Developers") },
            { role: "reviewer", label: screen.copy("Reviewers") }]
        // One leader, always; the number of developers and of reviewers (T-23) is a choice.
        readonly property int mostDevelopers: 5
        readonly property int total: plan.leader.count + plan.developer.count + plan.reviewer.count
        readonly property string advice:
            plan.reviewer.count === 0 ? "" :
            plan.developer.count > 3 && plan.reviewer.count < Fixtures.mostReviewers
                ? screen.copy("One reviewer keeps up with two or three developers; with more, reviews queue. A second reviewer shortens the queue.")
            : plan.reviewer.count > 1 ? screen.copy("Each task in review goes to one of the two reviewers, so two tasks are reviewed at the same time.")
            : plan.developer.provider === plan.reviewer.provider ? screen.copy("Developers on another provider than the reviewer get a more independent review.")
            : ""
        function withRole(role, patch) {
            const next = Object.assign({}, plan)
            next[role] = Object.assign({}, plan[role], patch)
            return next
        }
        function agentText(role) {
            const entry = Fixtures.providers.find(p => p.id === plan[role].provider)
            return (entry ? entry.label : plan[role].provider) + " · " + plan[role].model + " · " + plan[role].effort
        }
        title: screen.copy("New team in ") + repository
        // Wider than the kit's dialog: four short fields share a row, and so do a member's count,
        // model and context limit.
        width: parent ? Math.min(screen.px(900), parent.width - 2 * recipe.margin) : screen.px(900)
        onOpened: { newTeamBody.followEnd = false; newTeamBody.contentY = 0; teamStart.reset(); planFirst.checked = false; tried = false; teamName.text = ""; teamGoal.text = ""; teamBudget.text = String(Fixtures.turnBudget); plan = defaults; merges = "leader"; teamPermission.currentIndex = 1; teamReview.rounds = 2; teamReview.place = "board"; teamReview.developerFixesMinor = true; newTeamMembers.reset() }
        DialogBody {
            id: newTeamBody
            objectName: "newTeamBody"
            spacing: screen.px(12)
            // Before anything is filled in: what a team costs, and what to use instead.
            FaifoBanner {
                objectName: "newTeamScale"
                width: parent.width
                tone: FaifoTheme.BannerTone.Warning
                title: screen.copy("Teams are for enterprise-scale work")
                message: screen.copy("Planning, several agents and reviews can use a lot of your time and tokens. For a small or quick task, use one conversation instead.")
            }
            FaifoFieldRow {
                width: parent.width
                label: screen.copy("Name")
                stacked: true
                error: newTeamDialog.tried && teamName.text.trim() === "" ? screen.copy("Name the team.") : ""
                FaifoTextField {
                    id: teamName
                    objectName: "newTeamName"
                    width: parent.width
                    placeholderText: screen.copy("Onboarding rework")
                    Accessible.name: screen.copy("Name")
                    invalid: newTeamDialog.tried && text.trim() === ""
                }
            }
            // The leader's main input: the whole width, and it grows from three lines as it fills.
            TeamField {
                objectName: "newTeamGoal"
                width: parent.width
                label: screen.copy("Goal")
                moreName: screen.copy("About the goal")
                more: screen.copy("The leader breaks it into tasks and may ask the conversations it mentions for context.")
                error: teamGoal.problem
                TeamGoalField { id: teamGoal; width: parent.width; minimumLines: 3; language: screen.teamLanguage }
            }
            // Short fields, as many to a row as fit. What each one leaves to the user before the
            // team exists (merging, permissions) stays in view; the rest is behind an info button.
            TeamFieldGrid {
                id: teamGrid
                width: parent.width
                TeamField {
                    Layout.preferredWidth: teamGrid.span(1)
                    Layout.alignment: Qt.AlignTop
                    label: screen.copy("Integration branch")
                    help: screen.copy("Reviewed tasks merge here; only you merge it onward.")
                    TeamFitSelect {
                        id: teamBranch
                        objectName: "newTeamBranch"
                        width: Math.min(fit, parent.width)
                        Accessible.name: screen.copy("Integration branch")
                        model: ["develop", "integration", "release/1.4"]
                    }
                }
                TeamField {
                    Layout.preferredWidth: teamGrid.span(1)
                    Layout.alignment: Qt.AlignTop
                    label: screen.copy("Language")
                    help: screen.copy("For the team page, updates and decisions.")
                    TeamFitSelect {
                        id: teamLanguage
                        objectName: "newTeamLanguage"
                        width: Math.min(fit, parent.width)
                        Accessible.name: screen.copy("Language")
                        model: screen.languages.map(language => language.name)
                        onActivated: newTeamDialog.languagePicked = true
                        Connections {
                            target: teamGoal
                            function onTextChanged() {
                                if (!newTeamDialog.languagePicked && /[ăâđêôơưạảấầẩẫậắằẳẵặẹẻẽếềểễệỉịĩọỏốồổỗộớờởỡợụủũứừửữựỳỵỷỹ]/i.test(teamGoal.text))
                                    teamLanguage.currentIndex = 1
                            }
                        }
                    }
                }
                // What the leader and the developers may do without asking, as the composer's Mode
                // lists it. The reviewer is not in it: a review is always read-only.
                TeamField {
                    objectName: "newTeamPermissions"
                    Layout.columnSpan: teamGrid.cells(2)
                    Layout.preferredWidth: teamGrid.span(2)
                    Layout.alignment: Qt.AlignTop
                    label: screen.copy("Permissions")
                    help: screen.copy(Fixtures.permissionModes[teamPermission.currentIndex].description + ".")
                          + " " + screen.copy("For the leader and the developers; a Claude reviewer stays read-only.")
                    moreName: screen.copy("About permissions")
                    more: screen.copy("Change it for one member in its conversation. A Codex reviewer needs Full access.")
                    TeamFitSelect {
                        id: teamPermission
                        objectName: "newTeamPermission"
                        Accessible.name: screen.copy("Permissions")
                        model: Fixtures.permissionModes.map(mode => mode.label)
                        currentIndex: 1
                    }
                }
                TeamReviewFields {
                    id: teamReview
                    Layout.columnSpan: teamGrid.cells(2)
                    Layout.preferredWidth: teamGrid.span(2)
                    Layout.alignment: Qt.AlignTop
                    language: screen.teamLanguage
                }
                TeamField {
                    Layout.preferredWidth: teamGrid.span(1)
                    Layout.alignment: Qt.AlignTop
                    label: screen.copy("Merges tasks")
                    help: newTeamDialog.merges === "leader" ? screen.copy("After each task passes review.")
                                                            : screen.copy("The team asks you before each merge.")
                    TeamSegments {
                        objectName: "newTeamMerges"
                        Accessible.name: screen.copy("Merges tasks")
                        options: [screen.copy("The leader"), screen.copy("Me")]
                        chosen: newTeamDialog.merges === "user" ? 1 : 0
                        onActivated: index => newTeamDialog.merges = index === 1 ? "user" : "leader"
                    }
                }
                TeamField {
                    objectName: "newTeamTurns"
                    Layout.preferredWidth: teamGrid.span(1)
                    Layout.alignment: Qt.AlignTop
                    label: screen.copy("Automatic turns")
                    help: screen.copy("Then the team asks to continue.")
                    error: newTeamDialog.tried ? Fixtures.turnBudgetError(teamBudget.text) : ""
                    moreName: screen.copy("About automatic turns")
                    more: screen.copy("Turns members start on their own before the team asks you to continue. New teams start from Settings → Teams.")
                    FaifoTextField {
                        id: teamBudget
                        objectName: "newTeamBudget"
                        width: screen.px(72)
                        Accessible.name: screen.copy("Automatic turns")
                        Accessible.description: parent.parent.error
                        invalid: newTeamDialog.tried && Fixtures.turnBudgetError(text) !== ""
                    }
                }
                Column {
                    Layout.columnSpan: teamGrid.cells(2)
                    Layout.preferredWidth: teamGrid.span(2)
                    Layout.alignment: Qt.AlignTop
                    spacing: screen.px(8)
                    TeamCheck {
                        id: planFirst
                        boxName: "newTeamPlanFirst"
                        width: parent.width
                        text: screen.copy("Plan with the leader first")
                        description: screen.copy("You agree on the plan before the leader creates tasks.")
                    }
                    TeamCheck {
                        id: leaderWrites
                        boxName: "newTeamRequirements"
                        width: parent.width
                        text: screen.copy("The leader also writes the requirements")
                        description: screen.copy("Off: a separate conversation writes the acceptance criteria.")
                        checked: true
                    }
                }
                // A team that plans first starts with its plan, so it has no schedule yet.
                TeamScheduleFields {
                    id: teamStart
                    visible: !planFirst.checked
                    Layout.columnSpan: teamGrid.cells(2)
                    Layout.preferredWidth: teamGrid.span(2)
                    Layout.alignment: Qt.AlignTop
                    tried: newTeamDialog.tried
                    goal: teamGoal.text
                    language: screen.teamLanguage
                }
            }
            // Scaffold: the team's conversations, started with it instead of one by one.
            TeamMembersFields {
                id: newTeamMembers
                objectName: "newTeamContext"
                width: parent.width
                language: screen.teamLanguage
                plan: newTeamDialog.plan
                agentText: newTeamDialog.agentText
                mostDevelopers: newTeamDialog.mostDevelopers
                mostReviewers: Fixtures.mostReviewers
                advice: newTeamDialog.advice
                onCountChosen: (role, count) => newTeamDialog.plan = newTeamDialog.withRole(role, { count: count })
                onAgentRequested: role => { memberAgentDialog.target = role; memberAgentDialog.open() }
            }
        }
        actions: [
            FaifoButton { text: screen.copy("Cancel"); variant: FaifoTheme.ButtonVariant.Ghost; onClicked: newTeamDialog.reject() },
            FaifoButton {
                id: createButton
                objectName: "newTeamCreate"
                text: screen.copy("Create with ") + newTeamDialog.total + screen.copy(" members")
                variant: FaifoTheme.ButtonVariant.Primary
                onClicked: {
                    newTeamDialog.tried = true
                    const name = teamName.text.trim()
                    const contextValid = newTeamMembers.check()
                    if (name === "" || !contextValid || teamGoal.problem !== "" || Fixtures.turnBudgetError(teamBudget.text) !== "")
                        return
                    // The schedule can be longer than the dialog: go to what is wrong in it.
                    if (!planFirst.checked && teamStart.problem !== "") {
                        teamStart.focusProblem()
                        return
                    }
                    newTeamDialog.accept()
                    const created = screen.createTeam(newTeamDialog.repository, name, teamGoal.text.trim(), teamBranch.currentText,
                                      leaderWrites.checked, newTeamDialog.plan, newTeamDialog.merges, teamPermission.currentText,
                                      Number(teamBudget.text.trim()), { rounds: teamReview.rounds, place: teamReview.place, fixesMinor: teamReview.developerFixesMinor }, planFirst.checked, newTeamMembers.limits)
                    if (!planFirst.checked && teamStart.scheduled) screen.window.scheduleStore.save({
                        name: screen.copy("Start team ") + name, prompt: teamGoal.text.trim(), kind: "team-start", target: 2,
                        teamId: created, teamName: name, conversation: screen.team.members[0].number, rule: 0,
                        date: teamStart.date, time: teamStart.time, zone: teamStart.zone, days: [], hours: "4", busy: 0, missed: 0 })
                    if (!planFirst.checked && teamStart.recurring) screen.window.scheduleStore.save(Object.assign({}, teamStart.recurringDraft, {
                        name: screen.copy("Morning release brief"), prompt: teamStart.workOrder, target: 2, teamId: created, teamName: name,
                        conversation: screen.team.members[0].number, date: teamStart.date, busy: 0, missed: 0 }))
                }
            }
        ]
    }

    // T-40: the team's review, changed while it runs; tasks in review keep theirs.
    FaifoDialog {
        id: reviewDialog
        title: screen.copy("Review for ") + (screen.team ? screen.team.name : "")
        onOpened: { reviewFields.rounds = screen.reviewRounds; reviewFields.place = screen.reviewPlace; reviewFields.developerFixesMinor = screen.developerFixesMinor }
        DialogBody {
            objectName: "teamReviewBody"
            TeamReviewFields {
                language: screen.teamLanguage
                id: reviewFields
                width: parent.width
                note: screen.copy("Applies to tasks that enter review from now; a review in progress keeps its rounds and place.")
            }
        }
        actions: [
            FaifoButton { text: screen.copy("Cancel"); variant: FaifoTheme.ButtonVariant.Ghost; onClicked: reviewDialog.reject() },
            FaifoButton {
                objectName: "teamReviewSave"
                text: screen.copy("Save")
                variant: FaifoTheme.ButtonVariant.Primary
                onClicked: {
                    reviewDialog.accept()
                    screen.changeReview(reviewFields.rounds, reviewFields.place, reviewFields.developerFixesMinor)
                }
            }
        ]
    }

    TeamContextDialog {
        id: contextDialog
        objectName: "teamContextDialog"
        teamName: screen.team ? screen.team.name : ""
        language: screen.teamLanguage
        reviewers: screen.reviewers
        limits: screen.contextLimits
        saving: screen.contextSave !== null && !!screen.team && screen.contextSave.team === screen.team.id
        onSaveRequested: limits => screen.saveContext(limits)
    }

    // The team's own budget, changed while it runs (ADR 0114, open point 2).
    FaifoDialog {
        id: turnBudgetDialog
        property bool tried: false
        readonly property string error: tried ? Fixtures.turnBudgetError(turnBudgetField.text) : ""
        title: screen.copy("Automatic turns for ") + (screen.team ? screen.team.name : "")
        onOpened: { tried = false; turnBudgetField.text = String(screen.turnBudget) }
        DialogBody {
            FaifoFieldRow {
                width: parent.width
                label: screen.copy("Automatic turns")
                help: screen.copy("Applies from the next automatic turn. The ") + screen.automaticTurns + screen.copy(" turns used stay counted")
                      + (screen.team && screen.team.pausedReason === "budget"
                         ? screen.copy("; a budget that leaves turns resumes the team.") : ".")
                error: turnBudgetDialog.error
                Item {
                    implicitHeight: turnBudgetField.implicitHeight
                    FaifoTextField {
                        id: turnBudgetField
                        objectName: "teamTurnBudget"
                        width: screen.px(72)
                        Accessible.name: screen.copy("Automatic turns")
                        Accessible.description: turnBudgetDialog.error
                        invalid: turnBudgetDialog.error !== ""
                    }
                }
            }
        }
        actions: [
            FaifoButton { text: screen.copy("Cancel"); variant: FaifoTheme.ButtonVariant.Ghost; onClicked: turnBudgetDialog.reject() },
            FaifoButton {
                text: screen.copy("Save")
                variant: FaifoTheme.ButtonVariant.Primary
                onClicked: {
                    turnBudgetDialog.tried = true
                    if (Fixtures.turnBudgetError(turnBudgetField.text) !== "")
                        return
                    turnBudgetDialog.accept()
                    screen.changeTurnBudget(Number(turnBudgetField.text.trim()))
                }
            }
        ]
    }

    FaifoDialog {
        id: disbandDialog
        title: screen.copy("Delete ") + (screen.team ? screen.team.name : "") + "?"
        // FaifoDialog lays its body out; a column gives the text its width.
        Column {
            width: disbandDialog.availableWidth
            Label {
                width: parent.width
                text: screen.copy("The team, its tasks and their history are removed. Every conversation, worktree, branch and pull request stays.")
                color: FaifoTheme.t.textSecondary
                wrapMode: Text.Wrap
                elide: Text.ElideNone
                lineHeight: 1.4
            }
        }
        actions: [
            FaifoButton { text: screen.copy("Cancel"); variant: FaifoTheme.ButtonVariant.Ghost; onClicked: disbandDialog.reject() },
            FaifoButton {
                text: screen.copy("Delete team")
                variant: FaifoTheme.ButtonVariant.Danger
                onClicked: {
                    disbandDialog.accept()
                    screen.deleteTeam()
                    // Its conversations are back among the repository's own.
                    screen.window.screen = "workspace"
                }
            }
        ]
    }
}
