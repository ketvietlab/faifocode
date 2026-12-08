// SPDX-License-Identifier: MPL-2.0
.pragma library

// `teams/epics`: the release board's eight small tasks regrouped into three epics. Each epic
// is one branch, one pull request and one review; its steps are the tasks it replaces, each with
// the acceptance criteria that task had. A step is done when every criterion of it is met.
// A step's `kind` is "follow_up" (added from a review finding) or "verify" (a check on a real
// machine); `review` on a step marks a checkpoint the owner asked the reviewer for.

var tasks = [
    { id: "E-1", title: "Keyboard-first trail picker", owner: "2035", lane: "Trail picker",
      state: "doing", pr: "#412", branch: "feat/keyboard-trail-picker", worktree: "cinder-trail-picker",
      dependsOn: "",
      description: "Make the trail picker usable from the keyboard alone, from the filter to the opened trail, "
                   + "with libraries of any size.",
      steps: [
          { text: "Keep keyboard focus after filtering", state: "done", commit: "a41c9e2",
            criteria: [{ text: "Pressing Enter or Down in the filter field moves focus to the first matching trail, and Up from the first result returns to the filter with its text and caret position unchanged", done: true }] },
          { text: "Open the selected trail with Enter", state: "done", commit: "7be0d13",
            review: "Checkpoint review passed, no findings",
            criteria: [{ text: "Enter on a focused result opens that trail in the field editor, Escape closes the picker without changing the open trail, and focus returns to the control that opened the picker", done: true }] },
          { text: "Handle 0, 1 and 200 saved trails", state: "doing",
            criteria: [{ text: "With an empty filter, the five most recently opened trails appear first in the order they were opened, followed by every other saved trail in alphabetical order", done: true }, { text: "Typing in the filter while a result is focused keeps focus on the filter field, and the result list updates within 50 ms for a library of 200 trails on the reference laptop", done: true }, { text: "Automated tests cover libraries of 0, 1 and 200 saved trails; with 200 trails the picker opens in under 150 ms and scrolling to the last trail keeps the selection visible", done: false }] },
          { text: "Offer a way to save a trail when the library is empty", state: "todo",
            criteria: [{ text: "With no saved trails the picker shows an explanation and a Save current trail button; activating it from the keyboard saves the trail and shows it selected in the list", done: false }] },
          { text: "Reach the observation field and Save offline with Tab", state: "todo",
            criteria: [{ text: "From the trail title, Tab reaches the observation field and then Save offline in that order, each with a visible focus ring, and Shift+Tab walks back the same way", done: false }] },
          { text: "Announce the result count to screen readers", state: "todo", kind: "follow_up",
            from: "Review checkpoint, finding p2",
            criteria: [{ text: "After each change to the filter, VoiceOver and Orca announce the number of matching trails once, without repeating the announcement while the user keeps typing", done: false }] }
      ],
      history: [
          { when: "Today, 09:14", text: "@agent/4821 created E-1 from the release goal" },
          { when: "Today, 10:42", text: "@agent/4583 passed the checkpoint after step 2" },
          { when: "Today, 10:44", text: "@agent/4821 added step 6 from the checkpoint's p2 finding" }] },
    { id: "E-2", title: "Offline notes survive and sync", owner: "8213", lane: "Offline QA",
      state: "blocked", pr: "#405", branch: "feat/offline-notes", worktree: "cinder-trail-offline-notes",
      dependsOn: "", decision: "D-1",
      description: "A note written offline keeps its text across a restart, shows as pending in settings, "
                   + "and uploads once.",
      steps: [
          { text: "Restore a saved note after restart", state: "done", commit: "c2f81aa",
            criteria: [{ text: "Quitting with the network off and starting again restores every unsent note with its full text, photos and trail, and the note editor reopens on the note that was being edited", done: true }] },
          { text: "Do not queue a duplicate upload on restore", state: "done", commit: "19d4e70",
            criteria: [{ text: "A restored note is uploaded exactly once when the network returns; the sync log and the server show one record for it even after three restarts while offline", done: true }] },
          { text: "Show pending sync in settings", state: "done", commit: "e03b5f1",
            criteria: [{ text: "Settings → Offline shows the number of notes waiting to sync and the time of the last successful upload, and the count updates without reopening Settings", done: true }, { text: "When the queued notes finish uploading the count returns to zero within five seconds; a failed upload keeps the note in the count and shows why it failed", done: true }] },
          { text: "Verify an offline note on Linux", state: "blocked", kind: "verify", waits: "D-1",
            criteria: [{ text: "On the Linux release build with networking disabled, a new note with text and one photo saves, appears in the trail's notes, and is marked as waiting to sync", done: false }, { text: "After a full restart of the Linux machine, still offline, the note is present with its photo and still marked as waiting to sync; the result is recorded in the release checklist", done: false }] }
      ],
      history: [
          { when: "Yesterday, 16:20", text: "@agent/8213 finished steps 1 and 2 on #405" },
          { when: "Today, 10:50", text: "@agent/8213 finished step 3 on the same branch" },
          { when: "Today, 11:05", text: "Step 4 waits for the dataset choice (D-1)" }] },
    { id: "E-3", title: "Publish the offline release notes", owner: "8215", lane: "",
      state: "todo", pr: "", branch: "", worktree: "", dependsOn: "E-1, E-2", decision: "D-2",
      splitReason: "Merges separately: the notes ship after the release gate, and can be reverted alone.",
      steps: [
          { text: "Write the notes and where queued notes appear", state: "todo",
            criteria: [{ text: "The offline guide explains where queued notes appear, how to see why one has not synced, and what happens to them on sign-out, with a screenshot of the Settings count", done: false }] },
          { text: "Check the Linux release gate", state: "todo", kind: "verify",
            criteria: [{ text: "The Linux release gate passes on the bundled trail dataset chosen in D-1, and its run is linked from the release notes with the build number it tested", done: false }] }
      ],
      history: [{ when: "Today, 09:22", text: "@agent/4821 created E-3 as its own epic: it merges separately" }] }
]

// An epic's criteria are its steps' criteria.
tasks.forEach(function (task) {
    task.criteria = [].concat.apply([], task.steps.map(function (step) { return step.criteria }))
})

var updates = [
    { icon: "check", text: "E-1 checkpoint passed after step 2",
      detail: "@agent/4583 · keyboard focus and Enter verified · 1 p2 finding became step 6", when: "24 min ago" },
    { icon: "clock", text: "E-2 step 4 is blocked on a decision", detail: "@agent/8213 · D-1 waits for you", when: "55 min ago" },
    { icon: "pull-request", text: "E-2 finished step 3 on #405", detail: "@agent/8213 · same branch, no new review", when: "1 hour ago" }
]

function stepsDone(task) {
    return (task.steps || []).filter(function (s) { return s.state === "done" }).length
}

// The step the owner is on: the first one not done.
function currentStep(task) {
    var steps = task.steps || []
    for (var i = 0; i < steps.length; ++i)
        if (steps[i].state !== "done") return { index: i, step: steps[i] }
    return null
}

// What each member does on the epics board.
var memberNow = {
    "4821": "Tracking E-1 and E-2",
    "2035": "E-1 · step 3 of 6",
    "8213": "E-2 · step 4 waits for D-1",
    "8215": "E-3 · starts after E-1 and E-2",
    "4583": "E-1 · checkpoint passed"
}
