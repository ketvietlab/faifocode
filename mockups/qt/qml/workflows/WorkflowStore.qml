// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data

// The flows over one fixture. What happens in one shows in the others: a merged pull request
// frees its worktree, a new worktree joins the list, and a rewind changes the diff under review.
QtObject {
    id: store

    property DiffReviewModel review: DiffReviewModel {}
    property AttentionModel attention: AttentionModel {
        pulls: store.pulls
        builds: store.builds
        onOfflineChanged: store.resources.offline = offline
    }
    property PrStatusModel pulls: PrStatusModel {
        onChanged: number => store.attention.unread(number)
        onMerged: number => store.resources.setRequest(number, "Merged")
    }
    property WorktreeSetupModel setup: WorktreeSetupModel { onCreated: entry => store.resources.add(entry) }
    property BuildModel builds: BuildModel {
        setup: store.setup
        onFailedNow: build => store.attention.unreadConversation(build.repo, build.conversation)
    }
    property WorktreeResourceModel resources: WorktreeResourceModel {
        inUse: store.foldersInUse
        onRemoved: worktree => store.setup.forget(store.setup.idOf(worktree.repo, worktree.branch))
    }
    // Folders that a setup or a build still works from, with what the user should know.
    readonly property var foldersInUse: {
        const result = ({})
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
        onRewound: turn => {
            const set = store.review.setOf(Data.storyWorktree)
            store.beforeRewind = { files: set.files, version: set.version }
            store.review.setVersion(Data.storyWorktree, turn <= 12 ? "rewound-all" : "rewound")
            store.builds.touch("w-pending-sync")
        }
        onUndone: {
            store.review.setFiles(Data.storyWorktree, store.beforeRewind.files, store.beforeRewind.version)
            store.builds.touch("w-pending-sync")
        }
        onBusyChanged: {
            store.resources.patch("w-pending-sync", { busy: busy })
            store.review.setBusy(Data.reviewSet.repo, conversation, busy)
        }
    }

    // Puts every flow back to its start, then opens the asked state of one of them.
    function load(flow, state) {
        for (const model of [review, attention, pulls, setup, builds, resources, rewind])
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
        const w = resources.worktrees.find(x => x.repo === repo && x.branch === branch)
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
