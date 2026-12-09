.pragma library

function round(teamId, number, pullRequest) {
    const artifact = (teamId === "onboarding-planning" ? "customer-onboarding" : teamId) + "-" + number
    return {
        number: number,
        path: "docs/plans/" + artifact + ".md",
        branch: "planning/" + artifact,
        pr: pullRequest,
        revision: 0,
        state: "empty",
        scopeRevision: 0,
        verdictRevision: 0,
        impactTask: "",
        impactRevision: 0,
        impactChoice: "",
        markdown: "",
        decision: "docs/decisions/onboarding-scope.md",
        atlas: "design/onboarding.ketatlas"
    }
}

function documents(teams) {
    const result = {}
    for (const team of teams) {
        for (const plan of team.mergedPlans || [])
            result[plan.path] = plan.markdown
        if (team.planning && team.planning.revision > 0)
            result[team.planning.path] = team.planning.markdown
    }
    return result
}

function suggestedMarkdown() {
    return "# Customer onboarding\n\n## Scope\n\n- Make the first workspace easier to find.\n- Preserve existing customer data.\n\n## Out of scope\n\n- Billing changes."
}

function draft(round, markdown) {
    if (!markdown.trim() || markdown === round.markdown || round.state === "merging" || round.state === "merged")
        return round
    return Object.assign({}, round, {
        revision: round.revision + 1, markdown: markdown, state: "draft"
    })
}

function eligible(round) {
    return round.revision > 0 && round.scopeRevision === round.revision && round.verdictRevision === round.revision
}

function act(round, action) {
    const revision = round.revision
    const state = round.state
    let patch
    if (action === "submit" && state === "draft")
        patch = { state: "owner" }
    if ((action === "keep-scope" || action === "approve-impact") && state === "owner" && round.impactTask)
        patch = { impactRevision: revision, impactChoice: action }
    if (action === "lock" && state === "owner" && (!round.impactTask || round.impactRevision === revision))
        patch = { state: "review", scopeRevision: revision }
    if (action === "revise" && state === "review")
        patch = { state: "changes", verdictRevision: 0 }
    if (action === "pass" && state === "review" && round.scopeRevision === revision)
        patch = { state: "approved", verdictRevision: revision }
    if (action === "merge" && (state === "approved" || state === "merge-error") && eligible(round))
        patch = { state: "merging" }
    if (action === "fail" && state === "merging")
        patch = { state: "merge-error" }
    if (action === "finish" && state === "merging" && eligible(round))
        patch = { state: "merged" }
    return patch ? Object.assign({}, round, patch) : round
}

function fixture(state) {
    let plan = round("onboarding-planning", 1, 241)
    const actions = {
        owner: ["submit"], review: ["submit", "lock"],
        changes: ["submit", "lock", "revise"],
        approved: ["submit", "lock", "pass"],
        stale: ["submit", "lock", "pass"],
        merging: ["submit", "lock", "pass", "merge"],
        "merge-error": ["submit", "lock", "pass", "merge", "fail"],
        merged: ["submit", "lock", "pass", "merge", "finish"]
    }
    if (state === "empty") return plan
    plan = draft(plan, suggestedMarkdown())
    for (const action of actions[state] || []) plan = act(plan, action)
    if (state === "stale") plan = draft(plan, plan.markdown + "\n- Include keyboard navigation.")
    if (state === "missing-reference") {
        plan.missingAtlas = true
        plan.path = "docs/plans/customer-experience/enablement/workspace-discovery-and-onboarding-for-cross-functional-teams.md"
    }
    return plan
}

function task(id, round) {
    return {
        id: id, title: "Make the workspace entry easier to find", state: "todo", owner: "",
        pr: "", branch: "", worktree: "", lane: "", dependsOn: "",
        criteria: [{ text: "The workspace entry is keyboard accessible.", done: false }],
        history: [{ when: "Just now", text: "Waiting for the owner to start work." }],
        plan: { path: round.path, revision: round.revision }
    }
}

function publish(round, tasks) {
    if (!round || round.state !== "merged" || !eligible(round)) return null
    let nextId = 1
    while (tasks.some(t => t.id === "T-" + nextId)) ++nextId
    const linked = tasks.map(t => t.id !== round.impactTask || round.impactChoice !== "approve-impact"
        ? t : Object.assign({}, t, {
            plan: { path: round.path, revision: round.revision },
            history: t.history.concat([{ when: "Just now", text: "Owner approved the revised scope. The running task was not restarted." }])
        }))
    const next = task("T-" + nextId, round)
    if (round.number > 1) next.title = "Verify the revised onboarding checklist"
    return linked.concat([next])
}

function reopen(teamId, previous, tasks, pullRequest) {
    const plan = round(teamId, previous ? previous.number + 1 : 1, pullRequest)
    const running = tasks.find(t => t.state === "doing")
    return Object.assign({}, plan, { impactTask: running ? running.id : "" })
}
