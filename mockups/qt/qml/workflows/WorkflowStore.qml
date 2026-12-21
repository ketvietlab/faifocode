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
        onOfflineChanged: store.resources.offline = offline
    }
    property PrStatusModel pulls: PrStatusModel {
        onChanged: number => store.attention.unread(number)
        onMerged: number => store.resources.setRequest(number, "Merged")
    }
    property WorktreeSetupModel setup: WorktreeSetupModel { onCreated: entry => store.resources.add(entry) }
    property WorktreeResourceModel resources: WorktreeResourceModel {}
    property RewindModel rewind: RewindModel {
        onRewound: turn => store.review.setVersion(Data.storyWorktree, turn <= 12 ? "rewound-all" : "rewound")
        onUndone: store.review.setVersion(Data.storyWorktree, "first")
        onBusyChanged: store.resources.patch("w-pending-sync", { busy: busy })
    }

    // Puts every flow back to its start, then opens the asked state of one of them.
    function load(flow, state) {
        for (const model of [review, attention, pulls, setup, resources, rewind])
            model.load("")
        const model = ({ review: review, attention: attention, setup: setup, resources: resources, rewind: rewind })[flow]
        if (model && state)
            model.load(state)
        if (flow === "resources" && state === "offline")
            attention.load("offline")
        if (flow === "attention")
            pulls.load(state)
    }
    // A pull request's row with its current state.
    function request(row) {
        const r = pulls.of(row.number)
        return r && r.known.length ? Object.assign({}, row, { state: r.state, draft: r.draft, checks: r.checks }) : row
    }
}
