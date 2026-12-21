// SPDX-License-Identifier: MPL-2.0
import QtQuick
import "WorkflowData.js" as Data

// The six flows over one fixture. What happens in one shows in the others: a merged pull request
// frees its worktree, a new worktree joins the list, and a rewind changes the diff under review.
QtObject {
    id: store

    property DiffReviewModel review: DiffReviewModel {}
    property AttentionModel attention: AttentionModel { onOfflineChanged: store.resources.offline = offline }
    property PrWatchModel watch: PrWatchModel { onMerged: number => store.resources.setRequest(number, "Merged") }
    property WorktreeSetupModel setup: WorktreeSetupModel { onCreated: entry => store.resources.add(entry) }
    property WorktreeResourceModel resources: WorktreeResourceModel {}
    property RewindModel rewind: RewindModel {
        onRewound: turn => store.review.setVersion(Data.storyWorktree, turn <= 12 ? "rewound-all" : "rewound")
        onUndone: store.review.setVersion(Data.storyWorktree, "first")
        onBusyChanged: store.resources.patch("w-pending-sync", { busy: busy })
    }

    // Puts every flow back to its start, then opens the asked state of one of them.
    function load(flow, state) {
        for (const model of [review, attention, watch, setup, resources, rewind])
            model.load("")
        const model = ({ review: review, attention: attention, watch: watch, setup: setup, resources: resources, rewind: rewind })[flow]
        if (model && state)
            model.load(state)
        if (flow === "resources" && state === "offline")
            attention.load("offline")
    }
    // A pull request's row with what the watch has seen since.
    function request(row) {
        const w = watch.of(row.number)
        if (!w || !w.log.length) return row
        return Object.assign({}, row, { state: w.state, draft: w.draft, checks: w.checks || row.checks })
    }
}
