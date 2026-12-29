// SPDX-License-Identifier: MPL-2.0
.pragma library

// One linked fixture for the review, attention, worktree and rewind flows. Task T-6,
// pull request #418, the worktree feat/pending-sync and @agent/8215 run through all of them, so the
// flows can be shown one after the other. Everything here is fictional; nothing runs.

var mac = "This Mac"
var linux = "Linux · cinder-build"
var storyWorktree = "feat/pending-sync"
var storyRequest = 418
var storyAgent = "8215"
// The conversation whose agent checks the app in a browser.
var browserAgent = "4583"

// Diff review -------------------------------------------------------------------------------

var settingsDiff =
    "@@ -18,5 +18,9 @@ SettingsPage\n" +
    "     SettingsSection {\n" +
    "         title: qsTr(\"Sync\")\n" +
    "+        SettingsRow {\n" +
    "+            label: qsTr(\"Pending\")\n" +
    "+            value: syncQueue.pendingCount\n" +
    "+        }\n" +
    "         SyncToggle { id: syncToggle }\n" +
    "         LastSyncRow { queue: syncQueue }\n" +
    "     }\n" +
    "@@ -41,3 +45,4 @@ LastSyncRow\n" +
    "     Text {\n" +
    "-        text: qsTr(\"Last sync: %1\").arg(queue.lastSync)\n" +
    "+        text: queue.online ? qsTr(\"Last sync: %1\").arg(queue.lastSync)\n" +
    "+                           : qsTr(\"Offline\")\n" +
    "     }\n"
var countHunk =
    " int SyncQueue::pendingCount() const {\n" +
    "-    return pending_.size();\n" +
    "+    int waiting = pending_.size();\n" +
    "+    if (uploading_)\n" +
    "+        ++waiting;\n" +
    "+    return waiting;\n" +
    " }\n"
var uploadedHunk =
    " void SyncQueue::onUploaded(const Batch& batch) {\n" +
    "     pending_.remove(batch);\n" +
    "+    emit pendingCountChanged();\n" +
    " }\n"
var queueDiff =
    "@@ -40,8 +40,6 @@ void SyncQueue::flush()\n" +
    "     const auto batch = pending_.takeNext(kBatchSize);\n" +
    "     if (batch.empty())\n" +
    "         return;\n" +
    "-    if (!online_) {\n" +
    "-        emit uploadFailed(tr(\"No connection\"));\n" +
    "-        return;\n" +
    "-    }\n" +
    "+    if (!online_)\n" +
    "+        return;\n" +
    "     upload(batch);\n" +
    "@@ -71,3 +69,6 @@ int SyncQueue::pendingCount() const\n" + countHunk +
    "@@ -96,3 +97,4 @@ void SyncQueue::onUploaded()\n" + uploadedHunk
// The agent edited flush() while the user was reading: the first hunk differs, the others moved.
var queueDiffEdited =
    "@@ -40,8 +40,8 @@ void SyncQueue::flush()\n" +
    "     const auto batch = pending_.takeNext(kBatchSize);\n" +
    "     if (batch.empty())\n" +
    "         return;\n" +
    "     if (!online_) {\n" +
    "-        emit uploadFailed(tr(\"No connection\"));\n" +
    "+        emit waitingForNetwork(pending_.size());\n" +
    "         return;\n" +
    "     }\n" +
    "     upload(batch);\n" +
    "@@ -71,3 +71,6 @@ int SyncQueue::pendingCount() const\n" + countHunk +
    "@@ -96,3 +99,4 @@ void SyncQueue::onUploaded()\n" + uploadedHunk
// After a rewind to before turn 13 or 14 only turn 12's count change is left; to before turn 12, none.
var queueDiffRewound = "@@ -71,3 +71,6 @@ int SyncQueue::pendingCount() const\n" + countHunk
var testsDiff =
    "@@ -52,3 +52,9 @@ SyncTests::flushesInOrder\n" +
    "     QCOMPARE(sent.size(), 3);\n" +
    " }\n" +
    "+\n" +
    "+void SyncTests::countsPendingNotes() {\n" +
    "+    SyncQueue queue;\n" +
    "+    queue.add(note(\"Ember Ridge\"));\n" +
    "+    QCOMPARE(queue.pendingCount(), 1);\n" +
    "+}\n" +
    " \n"

function reviewFiles(version) {
    var settings = { name: "SyncSettings.qml", path: "src/settings", added: 6, removed: 1, diff: settingsDiff }
    var tests = { name: "sync-tests.cpp", path: "tests", added: 6, removed: 0, diff: testsDiff }
    if (version === "rewound-all")
        return [settings]
    if (version === "rewound")
        return [settings, { name: "SyncQueue.cpp", path: "src/sync", added: 4, removed: 1, diff: queueDiffRewound }]
    if (version === "edited")
        return [settings, { name: "SyncQueue.cpp", path: "src/sync", added: 6, removed: 2, diff: queueDiffEdited }, tests]
    return [settings, { name: "SyncQueue.cpp", path: "src/sync", added: 7, removed: 5, diff: queueDiff }, tests]
}
var reviewSet = {
    worktree: storyWorktree, branch: storyWorktree, repo: "cinder-trail", task: "T-6", request: storyRequest, version: "first",
    owner: storyAgent,
    // Who works in this worktree or leads the task. The owner comes first and is the default.
    targets: [
        { number: "8215", title: "Offline settings", role: "Owner of T-6", busy: true },
        { number: "4821", title: "Release handoff", role: "Team leader", busy: false }
    ],
    // The team's own review. Notes never change it.
    review: { task: "T-6", reviewer: "4583", state: "In review", openFindings: 1, commit: "c41f7e2" }
}
var sampleNotes = [
    { path: "src/sync/SyncQueue.cpp", hunk: 0, first: 3, last: 6,
      text: "Keep the error branch. Without it a failed upload looks like a finished one." },
    { path: "src/sync/SyncQueue.cpp", hunk: 1, first: 2, last: 5,
      text: "Add a test for the count while an upload is running." },
    { path: "src/settings/SyncSettings.qml", hunk: 1, first: 3, last: 3,
      text: "Say “Waiting for a connection” instead of “Offline”." }
]

// Attention ---------------------------------------------------------------------------------

// `group`: reply (waits for an answer), check (a failure to look at) or done (finished, unread).
// Two entries with one decisionId are one decision that shows in two places. `card` gives the
// conversation the fact itself, for transcripts that do not hold it.
var attention = [
    { id: "a-d1-team", group: "reply", decisionId: "D-1", repo: "cinder-trail", machine: mac, team: "release",
      conversation: "4821", title: "Which dataset should the Linux offline check use?",
      detail: "Cinder Trail 1.4 · T-5 waits for this", when: "8 min ago" },
    { id: "a-d1-chat", group: "reply", decisionId: "D-1", repo: "cinder-trail", machine: mac, conversation: "8213",
      title: "Which dataset should the Linux offline check use?", detail: "Verify trail picker", when: "8 min ago" },
    { id: "a-3366", group: "reply", decisionId: "Q-3366", repo: "cinder-trail", machine: mac, conversation: "3366",
      title: "What should the app show when no trails are saved?", detail: "Offline onboarding", when: "21 min ago" },
    { id: "a-7124", group: "reply", decisionId: "Q-7124", repo: "cinder-trail", machine: mac, conversation: "7124",
      title: "May I merge #41 and #42 into integration?", detail: "Review two pull requests", when: "34 min ago" },
    { id: "a-4822", group: "reply", decisionId: "Q-4822", repo: "cinder-trail", machine: mac, conversation: "4822",
      title: "Should the hotfix include the tile cache fix?", detail: "Prepare the hotfix", when: "50 min ago",
      card: { text: "The cache fix is ready but has no Linux run yet. Leaving it out ships the hotfix today.",
              options: ["Leave it out", "Include it"] } },
    { id: "a-7542", group: "reply", decisionId: "Q-7542", repo: "cinder-trail", machine: mac, conversation: "7542",
      title: "May I delete the old picker fixtures?", detail: "Check this worktree", when: "1 hour ago",
      card: { text: "Four files under tests/fixtures/picker are no longer read by any test.",
              options: ["Delete them", "Keep them"] } },
    { id: "a-d2", group: "reply", decisionId: "D-2", repo: "cinder-trail", machine: mac, team: "release",
      conversation: "4821", title: "Which languages should the offline guide ship in?",
      detail: "Cinder Trail 1.4 · T-8 waits for this", when: "2 hours ago" },
    { id: "a-6120", group: "check", repo: "cinder-trail", machine: mac, conversation: "6120",
      title: "The provider stopped responding", detail: "Profile the editor startup", when: "12 min ago" },
    { id: "a-7310", group: "check", repo: "cinder-trail", machine: mac, conversation: "7310",
      title: "The turn ended: sign-in expired", detail: "Speed up the cold start", when: "40 min ago" },
    { id: "a-8213", group: "done", repo: "cinder-trail", machine: mac, conversation: "8213",
      title: "Finished with a work report", detail: "Verify trail picker", when: "16 min ago", report: true },
    { id: "a-6188", group: "reply", decisionId: "Q-6188", repo: "cinder-trail-lab", machine: linux, conversation: "6188",
      title: "May I compact the journal on cinder-build?", detail: "Journal size warning", when: "26 min ago",
      card: { text: "Compacting needs about 4 GB of free space and pauses this conversation for a few minutes.",
              options: ["Compact it", "Not now"] } },
    { id: "a-6203", group: "check", repo: "cinder-trail-lab", machine: linux, conversation: "6203",
      title: "The offline sync trace failed", detail: "Trace an offline sync failure", when: "31 min ago",
      card: { text: "sync-trace stopped: the recorded session has no entries after 13:47.", log:
              "$ sync-trace --session ember-ridge\nreading 1,204 entries\nerror: no entries after 13:47:12\nexit code 2" } },
    { id: "a-7992", group: "done", repo: "cinder-trail-lab", machine: mac, conversation: "7992",
      title: "Finished: focus stays in the picker", detail: "Trail picker focus", when: "55 min ago" }
]
// What cinder-build did while it was out of reach. The first event repeats a question that is
// already listed; reconnecting must not list it twice.
var attentionAfterReconnect = [
    { add: { id: "a-6188-again", group: "reply", decisionId: "Q-6188", repo: "cinder-trail-lab", machine: linux,
             conversation: "6188", title: "May I compact the journal on cinder-build?",
             detail: "Journal size warning", when: "26 min ago" } },
    { add: { id: "a-1187", group: "reply", decisionId: "Q-1187", repo: "cinder-trail-lab", machine: linux,
             conversation: "1187", title: "Which prompt should open a blank note?", detail: "Offline note prompts",
             when: "3 min ago", card: { text: "Both prompts tested well. The short one fits a phone.",
             options: ["What do you see?", "Describe this place"] } } },
    { resolve: "a-6203", text: "The sync trace passed on its second run" }
]

// Pull requests in Attention ----------------------------------------------------------------

// Open pull requests and what links them to a conversation: the conversation itself, or the
// team tasks they serve. #424 serves two, so nobody but the user can say where it belongs.
var teamTitle = "Cinder Trail 1.4"
var linkedRequests = [
    { number: 418, title: "Show pending sync in settings", repo: "cinder-trail", machine: mac, head: "c41f7e2", checks: "Running",
      draft: true, team: "release", teamTitle: teamTitle, conversationTitle: "Offline settings",
      tasks: [{ task: "T-6", owner: storyAgent, title: "Show pending sync in settings" }] },
    { number: 421, title: "Verify queued uploads after reconnecting to the offline field library", repo: "cinder-trail", machine: mac,
      head: "77be310", checks: "Running", team: "release", teamTitle: teamTitle, conversationTitle: "Verify trail picker",
      tasks: [{ task: "T-5", owner: "8213", title: "Verify queued uploads" }] },
    { number: 424, title: "Share the offline banner", repo: "cinder-trail", machine: mac, head: "0f3d6aa", checks: "Running",
      team: "release", teamTitle: teamTitle,
      tasks: [{ task: "T-5", owner: "8213", title: "Verify queued uploads", conversationTitle: "Verify trail picker" },
              { task: "T-6", owner: storyAgent, title: "Show pending sync in settings", conversationTitle: "Offline settings" }] },
    { number: 427, title: "Say why a note waits to sync", repo: "cinder-trail", machine: mac, head: "3b8e5d1", checks: "Passed",
      team: "release", teamTitle: teamTitle, conversationTitle: "Offline settings",
      tasks: [{ task: "T-6", owner: storyAgent, title: "Show pending sync in settings" }] },
    { number: 430, title: "Hotfix 1.4.1", repo: "cinder-trail", machine: mac, head: "a91c04d", checks: "Running",
      conversation: "4822", conversationTitle: "Prepare the hotfix" },
    { number: 431, title: "Check atlas links before export", repo: "cinder-trail", machine: mac, head: "5e2b7f0", checks: "Running",
      conversation: "3372", conversationTitle: "Atlas Builder" }
]
var requestEventsBefore = [{ request: 421, id: "ci-880", kind: "failed", head: "77be310", seq: 1 }]
// Later events, in the order they arrive. `seq` is the order they happened in on that request.
var requestEvents = [
    { request: 430, id: "ci-901", kind: "failed", head: "a91c04d", seq: 1, text: "#430: tile-cache-tests failed" },
    { request: 430, id: "ci-901", kind: "failed", head: "a91c04d", seq: 1, text: "#430: the same failure again" },
    { request: 430, id: "comment-31", kind: "comment", seq: 2, text: "#430: Mira comments" },
    { request: 430, id: "comment-32", kind: "comment", seq: 3, text: "#430: Mira comments again" },
    { request: 431, id: "ci-911", kind: "failed", head: "5e2b7f0", seq: 1, text: "#431: atlas-links failed" },
    { request: 430, id: "push-51", kind: "push", head: "d02b9a4", seq: 5, text: "#430: new commit d02b9a4" },
    { request: 430, id: "ci-899", kind: "failed", head: "a91c04d", seq: 4, text: "#430: late failure of a91c04d" },
    { request: 430, id: "ci-903", kind: "passed", head: "d02b9a4", seq: 6, text: "#430: checks passed" },
    { request: 418, id: "ci-921", kind: "failed", head: "c41f7e2", seq: 1, text: "#418: sync-tests failed" },
    { request: 418, id: "review-7", kind: "changes", seq: 2, text: "#418: Mira requests changes" },
    { request: 418, id: "conflict-7", kind: "conflict", head: "c41f7e2", seq: 3, text: "#418: conflicts with release/1.4" },
    { request: 424, id: "ci-931", kind: "failed", head: "0f3d6aa", seq: 1, text: "#424: lint failed" },
    { request: 431, id: "ci-912", kind: "passed", head: "5e2b7f0", seq: 2, text: "#431: checks passed on a second run" },
    { request: 418, id: "push-52", kind: "push", head: "e77a013", seq: 4, text: "#418: new commit e77a013" },
    { request: 418, id: "ci-922", kind: "passed", head: "e77a013", seq: 5, text: "#418: checks passed" },
    { request: 418, id: "review-8", kind: "approved", seq: 6, text: "#418: Mira approves" },
    { request: 418, id: "merge-418", kind: "merged", head: "e77a013", seq: 7, text: "#418: merged into release/1.4" }
]
// How many of them each state has played.
var requestSteps = { "pull-requests": 5, "pull-requests-team": 12, "pull-requests-choose": 12, "pull-requests-merged": requestEvents.length }

// Worktree setup ----------------------------------------------------------------------------

// What the YAML file in each repository's .faifocode folder says, and the machine the repository
// is on. The other repositories have no such file.
var setups = {
    "cinder-trail": { machine: mac, folder: ".", approved: true,
        commands: ["cmake --preset dev", "tools/fetch-tiles.sh --small"],
        scripts: { "tools/fetch-tiles.sh": "4be1c09" } },
    "cinder-trail-lab": { machine: linux, folder: "lab", approved: false,
        commands: ["python3 -m venv .venv", ".venv/bin/pip install -r requirements.txt"], scripts: {} }
}
// The setup file differs on this branch, so approving develop's commands does not cover it.
var branchSetups = {
    "cinder-trail": { "integration": { commands: ["cmake --preset dev", "tools/fetch-tiles.sh --full", "tools/seed-notes.sh"],
                                       scripts: { "tools/fetch-tiles.sh": "9d20f7a", "tools/seed-notes.sh": "1c77e4b" } } }
}
var bases = { "cinder-trail": ["develop", "integration", "release/1.4"], "cinder-trail-lab": ["main"],
              "cinder-trail-mobile": ["develop"], "cinder-trail-notes": ["develop"], "cinder-trail-maps": ["main"] }
// Folders that the Worktrees list does not show: the other repositories and their worktrees.
var otherFolders = Object.keys(bases).map(function (name) { return "/workspace/" + name }).concat(["/workspace/cinder-trail-mobile-questions"])
var setupOutput = {
    "cmake --preset dev": "-- Configuring done (4.1s)\n-- Build files have been written to build/dev",
    "tools/fetch-tiles.sh --small": "Fetched 214 tiles for Ember Ridge",
    "tools/fetch-tiles.sh --full": "Fetched 9,812 tiles",
    "tools/seed-notes.sh": "Added 12 sample notes"
}
// The conversations that asked for the sample worktrees.
var setupOwners = { "feat/sync-badge": "9410", "docs/tile-guide": "5904" }
var setupFailure = "error: tiles.cinder.example did not answer\nFetched 0 of 214 tiles\nexit code 7"

// Builds on Runners -------------------------------------------------------------------------

// What a build adds after the setup commands, in the same job and folder.
var buildCommands = {
    "cinder-trail": { build: "cmake --build --preset dev", test: "ctest --preset dev -L sync" },
    "cinder-trail-lab": { build: ".venv/bin/python -m build", test: ".venv/bin/pytest -q" }
}
// One pool for every team. A label picks who may take a build, not which machine does.
var runners = [
    { name: "runner-linux-1", label: "linux-x64", tools: "Qt 6.8.2, GCC 14", online: true },
    { name: "runner-linux-2", label: "linux-x64", tools: "Qt 6.8.2, GCC 14", online: false },
    { name: "runner-windows-1", label: "windows-x64", tools: "Qt 6.8.2, MSVC 2022", online: false }
]
var runnerLabels = ["linux-x64", "windows-x64", "linux-arm64"]
// Another team's build that already holds the one free Runner.
var otherBuild = { worktree: "w-docs", repo: "cinder-trail", branch: "docs/1.4", base: "develop", conversation: "5911",
                   title: "Rewrite the build guide", team: "docs", teamTitle: "Docs refresh", source: mac }
var storyBuild = { worktree: "w-pending-sync", repo: "cinder-trail", branch: storyWorktree, base: "release/1.4", conversation: storyAgent,
                   title: "Offline settings", team: "release", teamTitle: teamTitle, source: mac }
var buildOutput = { build: "Built 214 targets", test: "31 tests passed" }
var buildFailures = {
    setup: "error: tiles.cinder.example did not answer\nexit code 7",
    build: "SyncQueue.cpp:74: error: 'uploading_' was not declared\nexit code 1",
    test: "sync-tests: 1 of 31 failed: waitsWhileOffline\nexit code 8"
}

// Worktrees ---------------------------------------------------------------------------------

var worktrees = [
    { id: "w-develop", repo: "cinder-trail", machine: mac, branch: "develop", path: "/workspace/cinder-trail",
      main: true, gb: 6.1, days: 0, active: "Now", agent: "9410" },
    { id: "w-pending-sync", repo: "cinder-trail", machine: mac, branch: storyWorktree, path: "/workspace/cinder-trail-pending-sync",
      gb: 3.4, days: 0, active: "Now", agent: "8215", base: "release/1.4", busy: true, task: "T-6", request: 418, requestState: "Open" },
    { id: "w-queued-uploads", repo: "cinder-trail", machine: mac, branch: "test/queued-uploads", path: "/workspace/cinder-trail-queued-uploads",
      gb: 2.9, days: 0, active: "1 hour ago", agent: "8213", task: "T-5", request: 421, requestState: "Open" },
    { id: "w-restore-note", repo: "cinder-trail", machine: mac, branch: "fix/restore-note", path: "/workspace/cinder-trail-offline-notes",
      gb: 4.2, days: 1, active: "Yesterday", agent: "8213", task: "T-2", request: 405, requestState: "Merged" },
    { id: "w-trail-picker", repo: "cinder-trail", machine: mac, branch: "fix/trail-picker", path: "/workspace/cinder-trail-picker",
      gb: 2.7, days: 0, active: "Today", agent: "2035", task: "T-1", request: 412, requestState: "Merged", uncommitted: 2 },
    { id: "w-docs", repo: "cinder-trail", machine: mac, branch: "docs/1.4", path: "/workspace/cinder-trail-docs",
      gb: 1.1, days: 12, active: "12 days ago", agent: "5911", unpushed: 3 },
    { id: "w-preview-pilot", repo: "cinder-trail-lab", machine: mac, branch: "feat/sample-preview-pilot", path: "/workspace/cinder-trail-lab-pilot",
      gb: 5.3, days: 23, active: "3 weeks ago", agent: "7992", request: 88, requestState: "Merged" },
    { id: "w-sync-timeout", repo: "cinder-trail-lab", machine: mac, branch: "fix/sync-timeout", path: "/workspace/cinder-trail-lab-relay",
      gb: 1.9, days: 9, active: "9 days ago", agent: "8503", request: 91, requestState: "Merged" },
    { id: "w-gpx", repo: "cinder-trail-lab", machine: mac, branch: "chore/gpx-fixtures", path: "/workspace/cinder-trail-lab-gpx",
      gb: 0.8, days: 36, active: "5 weeks ago", agent: "" },
    { id: "w-journal", repo: "cinder-trail-lab", machine: linux, branch: "feat/journal-storage", path: "/srv/work/cinder-trail-lab-journal",
      gb: 7.4, days: 2, active: "2 days ago", agent: "6188", unpushed: 1 }
]
// Found when cleanup checks each worktree again, after the preview.
var changedSincePreview = { "w-sync-timeout": { uncommitted: 1 } }
var cleanupFailures = { "w-gpx": "The folder is in use by a terminal. Close it, then try again." }

// Rewind ------------------------------------------------------------------------------------

var rewind = {
    conversation: storyAgent, worktree: storyWorktree, busyTurn: 15,
    turns: [
        { n: 15, when: "14:31", title: "Read the review finding", changes: [] },
        { n: 14, when: "14:12", title: "Stop flushing while offline and cover the count", changes: [
            { path: "src/sync/SyncQueue.cpp", kind: "edited",
              diff: "@@ -40,8 +40,6 @@ void SyncQueue::flush()\n         return;\n-    if (!online_) {\n-        emit uploadFailed(tr(\"No connection\"));\n-        return;\n-    }\n+    if (!online_)\n+        return;\n     upload(batch);\n" },
            { path: "tests/sync-tests.cpp", kind: "added", diff: testsDiff }] },
        { n: 13, when: "13:48", title: "Show “Offline” in the last sync row", changes: [
            { path: "src/settings/SyncSettings.qml", kind: "edited",
              diff: "@@ -45,3 +45,4 @@ LastSyncRow\n     Text {\n-        text: qsTr(\"Last sync: %1\").arg(queue.lastSync)\n+        text: queue.online ? qsTr(\"Last sync: %1\").arg(queue.lastSync)\n+                           : qsTr(\"Offline\")\n     }\n" },
            { path: "docs/sync.md", kind: "deleted",
              diff: "@@ -1,3 +0,0 @@\n-# Sync\n-\n-Notes upload when a connection returns.\n" }] },
        { n: 12, when: "13:20", title: "Count the notes that wait to sync", changes: [
            { path: "src/sync/SyncQueue.cpp", kind: "edited", diff: "@@ -71,3 +71,6 @@ int SyncQueue::pendingCount() const\n" + countHunk },
            { path: "src/settings/SyncSettings.qml", kind: "edited",
              diff: "@@ -18,3 +18,7 @@ SettingsPage\n         title: qsTr(\"Sync\")\n+        SettingsRow {\n+            label: qsTr(\"Pending\")\n+            value: syncQueue.pendingCount\n+        }\n         SyncToggle { id: syncToggle }\n" }] },
        { n: 9, when: "Dec 9", title: "Sketch the settings row", expired: true, changes: [] }
    ],
    // What the user changed in the same worktree, and after which turn.
    userChanges: [
        { path: "src/settings/SyncSettings.qml", after: 13, note: "You edited 2 lines at 14:02" },
        { path: "notes/field-check.md", after: 12, untracked: true, note: "Your file, never committed" }
    ]
}
