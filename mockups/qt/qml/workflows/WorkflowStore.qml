// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data
import "PullRequestData.js" as Requests

// The flows over one fixture. What happens in one shows in the others: a merged pull request
// frees its worktree, a new worktree joins the list and takes its conversation with it, and a rewind
// changes the diff under review.
QtObject {
    id: store

    property DiffReviewModel review: DiffReviewModel {}
    property BrowserWatchModel browser: BrowserWatchModel {}
    property AttentionModel attention: AttentionModel {
        pulls: store.pulls
        builds: store.builds
        onOfflineChanged: store.resources.offline = offline
    }
    property PrStatusModel pulls: PrStatusModel {
        onChanged: number => store.attention.unread(number)
        onMerged: number => store.resources.setRequest(number, "Merged")
    }
    property WorktreeSetupModel setup: WorktreeSetupModel {
        gone: store.resources.gone
        folders: store.resources.worktrees.map(w => ({ machine: w.machine, path: w.path, id: idOf(w.repo, w.branch) }))
        onCreated: entry => {
            // A branch can get a worktree again; what belonged to the one before does not come back.
            // Notes on a worktree that is still there are never dropped.
            if (store.isGone(entry.repo, entry.branch)) store.review.forget(store.review.keyFor(entry.repo, entry.branch))
            store.resources.add(entry)
            if (entry.conversation) store.move(entry.repo, entry.conversation, entry.branch)
        }
    }
    property BuildModel builds: BuildModel {
        setup: store.setup
        gone: store.resources.gone
        onFailedNow: build => store.attention.unreadConversation(build.repo, build.conversation)
    }
    property WorktreeResourceModel resources: WorktreeResourceModel {
        inUse: store.foldersInUse
        onRemoved: worktree => {
            store.setup.forget(store.setup.idOf(worktree.repo, worktree.branch))
            store.review.forget(store.review.keyFor(worktree.repo, worktree.branch))
            store.leave(worktree.repo, worktree.branch)
        }
    }
    // Branches of the conversations that moved to a worktree made for them, by "<repo>/<number>".
    property var moves: ({})
    signal moved(string repo, string conversation)
    // A repository's conversations, each in the worktree it is in now.
    function placed(repo, conversations) {
        return conversations.map(c => {
            const branch = moves[repo + "/" + c.number]
            return branch ? Object.assign({}, c, { worktree: branch }) : c
        })
    }
    // Moves a conversation, or with "" takes it back to where it was.
    function move(repo, conversation, branch) {
        const next = Object.assign({}, moves)
        if (branch) next[repo + "/" + conversation] = branch
        else delete next[repo + "/" + conversation]
        moves = next
        moved(repo, conversation)
    }
    function leave(repo, branch) {
        for (const key of Object.keys(moves)) {
            const [home, conversation] = key.split("/")
            if (!branch || (home === repo && moves[key] === branch)) move(home, conversation, "")
        }
    }
    // The diff of a conversation's worktree. A new worktree has none until something changes in it,
    // and one that was cleaned up has none any more.
    function openReview(repo, conversation, files) {
        const w = resources.find(repo, conversation.worktree)
        review.ensure(repo, conversation, isGone(repo, conversation.worktree) || (w && w.fresh) ? [] : files)
    }
    function isGone(repo, branch) { return !!resources.gone[resources.branchKey(repo, branch)] }
    // Someone edits a worktree, so cleanup keeps it. The first edit in a new one gives it the
    // sample diff.
    function editFiles(repo, branch, files) {
        const w = resources.find(repo, branch)
        if (isGone(repo, branch)) return
        builds.touch(w ? w.id : resources.branchKey(repo, branch))
        if (!w) return
        if (w.id === "w-pending-sync") rewind.editedSince = true
        resources.patch(w.id, { fresh: false, uncommitted: w.fresh ? files.length : Math.max(w.uncommitted || 0, 1) })
        if (!w.fresh) return
        const key = review.keyFor(repo, branch)
        if (review.setOf(key)) review.setFiles(key, files, "first")
    }
    // The agent changes a file that the user has open in the story's diff.
    function agentEdits() {
        review.setVersion(Data.storyWorktree, "edited")
        editFiles(Data.reviewSet.repo, Data.storyWorktree, [])
    }

    // The commit a pull request is at now.
    function headOf(number) { return pulls.of(number) ? pulls.of(number).head : Requests.ends[number].head }
    // The conversation of a pull request, or "" while the user has to choose.
    function ownerOf(number) { return pulls.of(number) ? pulls.of(number).target : Requests.ends[number].owner.number }
    // Opens what a pull request changes between its two ends. No worktree's diff is part of it.
    function openRequest(number, reading) {
        const r = pulls.of(number)
        const end = Requests.ends[number]
        const person = (id, title, role) => ({ number: id, title: title, role: role, busy: rewind.busy && id === rewind.conversation })
        const tasks = (r && r.tasks) || []
        const linked = r ? { number: r.conversation, title: r.conversationTitle } : end.owner
        review.openRequest({ key: Requests.keyOf(number), slug: Requests.slug, request: number, title: r ? r.title : end.title, repo: Requests.repo,
                             base: end.base, branch: end.branch, commit: headOf(number), target: ownerOf(number),
                             targets: tasks.length ? tasks.map(t => person(t.owner, t.conversationTitle || r.conversationTitle, "Developer of " + t.task))
                                                   : [person(linked.number, linked.title, "Linked conversation")],
                             review: tasks.length ? { task: tasks.map(t => t.task).join(", "), reviewer: Requests.reviewer } : null },
                           Requests.filesOf(number, headOf(number)), reading)
    }
    // The user goes on to the newest commit: each note follows its lines or asks for new ones.
    function readNewest(number) { review.setFiles(Requests.keyOf(number), Requests.filesOf(number, headOf(number)), headOf(number)) }
    // Sample steps of the story's pull request: drafts, then a new commit, then that commit open.
    function loadRequest(state) {
        openRequest(Data.storyRequest, false)
        const key = Requests.keyOf(Data.storyRequest)
        for (const note of ["drafts", "commit", "newest"].includes(state) ? Requests.sampleNotes : [])
            review.addNote(key, note.path, note.hunk, note.first, note.last, note.text)
        if (state === "commit" || state === "newest") pulls.receive(pulls.pushOf(Data.storyRequest))
        if (state === "newest") readNewest(Data.storyRequest)
    }
    // What still needs a folder, with what the user should know: notes on its diff, a setup, a build.
    readonly property var foldersInUse: {
        const result = ({})
        for (const n of review.notes) {
            const set = review.setOf(n.worktree)
            if (set && !set.slug) result[resources.branchKey(set.repo, set.branch)] = "Your notes on its diff are not sent"
        }
        for (const b of builds.builds)
            if (builds.needsFolder(b)) result[resources.branchKey(b.repo, b.branch)] = "A build waits to take its files"
        for (const r of setup.runs)
            if (["running", "waiting"].includes(r.status))
                result[resources.branchKey(r.repo, r.branch)] = r.status === "running" ? "Its setup is running" : "Its setup waits to run"
        return result
    }
    // The diff under review as it was before the last rewind, which is the one that can be undone.
    property var beforeRewind: null
    property RewindModel rewind: RewindModel {
        gone: !!store.resources.gone["w-pending-sync"]
        onRewound: turn => {
            const set = store.review.setOf(Data.storyWorktree)
            const w = store.resources.find(Data.reviewSet.repo, Data.storyWorktree)
            const version = turn <= 12 ? "rewound-all" : "rewound"
            store.beforeRewind = { files: set.files, version: set.version, uncommitted: w.uncommitted || 0, rewound: version }
            store.resources.patch(w.id, { uncommitted: Math.max(w.uncommitted || 0, result.files.length) })
            store.review.setVersion(Data.storyWorktree, version)
            store.builds.touch("w-pending-sync")
        }
        onUndone: {
            // What was edited after the rewind stays: in the diff, and as a reason to keep the folder.
            const before = store.beforeRewind
            if (store.review.setOf(Data.storyWorktree).version === before.rewound)
                store.review.setFiles(Data.storyWorktree, before.files, before.version)
            store.resources.patch("w-pending-sync", { uncommitted: Math.max(before.uncommitted, editedSince ? 1 : 0) })
            store.builds.touch("w-pending-sync")
        }
        onBusyChanged: {
            store.resources.patch("w-pending-sync", { busy: busy })
            store.review.setBusy(Data.reviewSet.repo, conversation, busy)
        }
    }

    // Puts every flow back to its start, then opens the asked state of one of them.
    function load(flow, state) {
        leave("", "")
        for (const model of [review, attention, pulls, setup, builds, resources, rewind, browser])
            model.load("")
        const model = ({ review: review, attention: attention, setup: setup, builds: builds, resources: resources, rewind: rewind })[flow]
        if (model && state)
            model.load(state)
        if (flow === "resources" && state === "offline")
            attention.load("offline")
        if (flow === "attention")
            pulls.load(state === "build-failed" ? "pull-requests-team" : state)
        if (state === "build-failed")
            builds.load("failed")
    }
    // What a setup or a build works on: a worktree and the conversation that asked. `team` is that
    // conversation's team, or null.
    function subjectFor(repo, branch, conversation, team) {
        const w = resources.find(repo, branch)
        return { worktree: w ? w.id : resources.branchKey(repo, branch), repo: repo, branch: branch, base: (w && w.base) || setup.baseOf(repo),
                 path: w ? w.path : setup.folderFor(repo, branch), source: w ? w.machine : setup.machineOf(repo),
                 conversation: conversation.number, title: conversation.title, team: team ? team.id : "", teamTitle: team ? team.name : "" }
    }
    // The pull requests of a team or of a conversation, with their current state. A request also
    // belongs to the conversation the user chose for it.
    function requestsFor(rows, team, repo, conversation) {
        return rows.filter(row => {
            if (team) return row.team === team
            const r = pulls.of(row.number)
            return row.repo.endsWith("/" + repo) && (row.conversations.includes(conversation) || (!!r && r.target === conversation))
        }).map(request)
    }
    // A pull request's row with its current state.
    function request(row) {
        const r = pulls.of(row.number)
        return r && r.known.length ? Object.assign({}, row, { state: r.state, draft: r.draft, checks: r.checks }) : row
    }
}
