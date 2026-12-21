// SPDX-License-Identifier: MPL-2.0
pragma Singleton
import QtQuick
import Faifo
import FaifoCodeMock.Native

// Deterministic sample data for every screen. Nothing here talks to a daemon, Git or a
// provider; the mock only presents these values.
QtObject {
    // Mermaid samples (mermaid/*.mmd), rendered ahead of time by tools/render_mermaid.py.
    readonly property var mermaid: ({
        sharedClock: Mock.resourceText(":/mermaid/shared-clock.mmd").trim(),
        agentTurn: Mock.resourceText(":/mermaid/agent-turn.mmd").trim()
    })
    readonly property var mermaidNames: ({ sharedClock: "shared-clock", agentTurn: "agent-turn" })

    // The rendering of a Mermaid fence in this theme; empty for a diagram the mock lacks.
    function mermaidImage(source, dark) {
        const text = source.trim()
        for (const key in mermaid) {
            if (mermaid[key] === text)
                return "qrc:/qt/qml/FaifoCodeMock/assets/mermaid/" + mermaidNames[key]
                    + (dark ? "-dark" : "-light") + "@2x.png"
        }
        return ""
    }

    // The browser captures an activity shows; the gallery opens them in the image viewer.
    readonly property var captures: ["sidebar", "editor", "settings"].map(name => ({
        source: "qrc:/qt/qml/FaifoCodeMock/assets/screenshot-" + name + ".png",
        caption: "Browser capture · " + name + ".png" }))
    // A member's role in its team (Fixtures.teams), drawn as a locked tag beside its
    // conversation. The team sets it; conversations carry no user tags (ADR 0117).
    // A team has one leader and this many developers at most (and one at least).
    readonly property int mostDevelopers: 5
    // T-23: a team has one or two reviewers.
    readonly property int mostReviewers: 2
    // ADR 0114, open point 2: Settings → Teams. A new team's automatic-turn budget starts from
    // this value; each team then keeps its own, which changing this one leaves alone.
    property int turnBudget: 40
    readonly property int fewestTurns: 5
    readonly property int mostTurns: 200
    // The daemon's refusal, in the same words, for a value it would refuse.
    function turnBudgetError(text) {
        const trimmed = String(text).trim()
        const value = Number(trimmed)
        return /^[0-9]+$/.test(trimmed) && value >= fewestTurns && value <= mostTurns ? ""
            : "Automatic turns are a whole number from " + fewestTurns + " to " + mostTurns + "."
    }
    readonly property var roleColors: ({ leader: "#b4436c", developer: "#5b6b7f", reviewer: "#7c5cd6" })
    function roleTag(role) {
        return { label: role.charAt(0).toUpperCase() + role.slice(1), color: roleColors[role] || "#5b6b7f" }
    }

    // The goal --open=new-team-goal types: paragraphs of context, a link and a mention.
    readonly property string longTeamGoal: "Make the first run explain itself: a new user should reach a first answer without reading the guide.\n\n"
        + "Context: the welcome tour was cut in 1.3 and support tickets doubled (see https://cinder-trail.example/issues/139). "
        + "@agent/8213 rebuilt the repository picker and knows where onboarding starts.\n\n"
        + "Out of scope: the account flow and pricing."
    readonly property var pullRequests: [
        { repo: "cinder-labs/cinder-trail", number: 418, title: "Show pending sync in settings",
          state: "Open", draft: true, checks: "Running", task: "T-6", team: "release", conversations: ["4821", "8215"] },
        { repo: "cinder-labs/cinder-trail", number: 421,
          title: "Verify queued uploads after reconnecting to the offline field library",
          state: "Open", checks: "Failed", task: "T-5", team: "release", conversations: ["4821", "8213"] },
        { repo: "cinder-labs/cinder-trail", number: 405, title: "Restore a saved note after restart",
          state: "Merged", checks: "Passed", task: "T-2", team: "release", conversations: ["4821", "2035"] },
        // Linked to two tasks, so it belongs to no conversation until the user chooses one.
        { repo: "cinder-labs/cinder-trail", number: 424, title: "Share the offline banner",
          state: "Open", checks: "Running", task: "T-5, T-6", team: "release", conversations: [] },
        // Conversations without a team.
        { repo: "cinder-labs/cinder-trail", number: 430, title: "Hotfix 1.4.1",
          state: "Open", checks: "Running", team: "", conversations: ["4822"] },
        { repo: "cinder-labs/cinder-trail", number: 431, title: "Check atlas links before export",
          state: "Open", checks: "Running", team: "", conversations: ["3372"] }
    ]
    readonly property var pullRequestsInterrupted: ["8213"]
    function pullRequestsFor(teamId, conversationNumber) {
        return pullRequests.filter(request => teamId ? request.team === teamId
                                      : request.conversations.includes(conversationNumber))
    }
    function hasOpenPullRequests(teamId, conversationNumber) {
        return pullRequestsFor(teamId, conversationNumber).some(request => request.state === "Open")
    }

    readonly property var repositories: [
        {
            name: "cinder-trail",
            conversations: [
                { number: "4821", title: "Release handoff", status: FaifoTheme.ConversationStatus.Completed,
                  canReview: true, worktree: "release/1.4", transcript: "turn-report", hasPlan: true, provider: "Codex",
                  providerId: "codex", model: "GPT-5.6 Luna", effort: "Medium" },
                { number: "2035", title: "Trail picker focus", status: FaifoTheme.ConversationStatus.Completed,
                  worktree: "develop", transcript: "activity", provider: "Cursor",
                  providerId: "cursor", model: "Composer 2", effort: "Default" },
                // A finished turn and a running one, both closed by the work report (Fixtures.turnReport).
                { number: "8213", title: "Verify trail picker", status: FaifoTheme.ConversationStatus.Completed,
                  unread: true, worktree: "develop", transcript: "report", provider: "Codex",
                  providerId: "codex", model: "GPT-5.6 Sol", effort: "Medium" },
                { number: "8215", title: "Offline settings", status: FaifoTheme.ConversationStatus.Working,
                  worktree: "feat/pending-sync", transcript: "report-running", provider: "Claude",
                  providerId: "claude", model: "Opus 5.5", effort: "Medium" },
                { number: "9410", title: "Profile cold start", status: FaifoTheme.ConversationStatus.Working,
                  canReview: true, worktree: "develop", transcript: "running" },
                { number: "3372", title: "Atlas Builder", status: FaifoTheme.ConversationStatus.Completed,
                  worktree: "develop", transcript: "atlas" },
                { number: "3366", title: "Offline onboarding", status: FaifoTheme.ConversationStatus.NeedsInput,
                  canReview: true, worktree: "feat/offline-onboarding", transcript: "question" },
                { number: "7124", title: "Review two pull requests", status: FaifoTheme.ConversationStatus.NeedsInput,
                  worktree: "release/1.4", transcript: "decision" },
                { number: "4822", title: "Prepare the hotfix", status: FaifoTheme.ConversationStatus.NeedsInput,
                  canReview: true, worktree: "fix/hotfix", transcript: "short", hasPlan: true,
                  provider: "Codex", providerId: "codex", model: "GPT-5.6 Luna", effort: "Medium" },
                { number: "9079", title: "Check this worktree", status: FaifoTheme.ConversationStatus.Completed,
                  worktree: "feat/offline-onboarding", transcript: "short" },
                // The turn finished with a request for approval: "Waiting for you", not Completed.
                { number: "7542", title: "Check this worktree", status: FaifoTheme.ConversationStatus.AwaitingReply,
                  worktree: "fix/trail-picker", transcript: "short" },
                // The reviewer of the Release 1.4 team (Fixtures.teams). A reviewer runs on Claude.
                { number: "4583", title: "Picker review", status: FaifoTheme.ConversationStatus.Working,
                  canReview: true, worktree: "fix/trail-picker", transcript: "running",
                  provider: "Claude", providerId: "claude", model: "Opus 5.5", effort: "High" },
                { number: "6120", title: "Profile the editor startup", status: FaifoTheme.ConversationStatus.Error,
                  worktree: "develop", transcript: "error" },
                // A turn the provider ended: the guide in the transcript (workspace/setup-expired…).
                { number: "7310", title: "Speed up the cold start", status: FaifoTheme.ConversationStatus.Error,
                  worktree: "develop", transcript: "setup", setup: "expired",
                  provider: "Claude", providerId: "claude", model: "Opus 5.5", effort: "Medium" },
                { number: "5904", title: "Draft release notes", status: FaifoTheme.ConversationStatus.Stopped,
                  worktree: "develop", transcript: "short" },
                // The rest of the Docs refresh team (teams).
                { number: "5911", title: "Rewrite the build guide", status: FaifoTheme.ConversationStatus.Completed,
                  worktree: "docs/1.4", transcript: "short" },
                { number: "5923", title: "Review the user guide", status: FaifoTheme.ConversationStatus.Completed,
                  canReview: true, worktree: "docs/1.4", transcript: "short",
                  provider: "Claude", providerId: "claude", model: "Opus 5.5", effort: "High" }
            ]
        },
        {
            name: "cinder-trail-lab",
            conversations: [
                { number: "7992", title: "Trail picker focus", status: FaifoTheme.ConversationStatus.Completed,
                  unread: true, worktree: "main", transcript: "activity" },
                { number: "8503", title: "Profile cold start", status: FaifoTheme.ConversationStatus.Working,
                  canReview: true, worktree: "main", transcript: "running" },
                // Every content type of one provider's journal (workspace/claude, codex, cursor).
                { number: "6120", title: "Fix the choppy sidebar spinner", status: FaifoTheme.ConversationStatus.Completed,
                  worktree: "main", transcript: "claude", provider: "Claude",
                  providerId: "claude", model: "Opus 5.5", effort: "Medium" },
                { number: "6188", title: "Journal size warning", status: FaifoTheme.ConversationStatus.Stopped,
                  worktree: "feat/journal-storage", transcript: "codex", provider: "Codex",
                  providerId: "codex", model: "GPT-5.6 Luna", effort: "Medium" },
                { number: "6203", title: "Trace an offline sync failure", status: FaifoTheme.ConversationStatus.Error,
                  worktree: "main", transcript: "cursor", provider: "Cursor",
                  providerId: "cursor", model: "Composer 2", effort: "Default" },
                { number: "1187", title: "Offline note prompts", status: FaifoTheme.ConversationStatus.Completed,
                  worktree: "develop", transcript: "short" },
                { number: "1204", title: "Pair a field phone", status: FaifoTheme.ConversationStatus.NotStarted,
                  worktree: "develop", transcript: "welcome" }
            ]
        }
    ]

    // The conversation's work report: what the agent reported through the `report` tool,
    // merged by key over four turns. The app counts it; cancelled items are not counted.
    readonly property var turnReport: ({
        title: "Trail picker release checks",
        turn: 4,
        activity: "Running picker tests on Linux",
        groups: [
            { title: "Implementation", items: [
                { key: "picker-focus", title: "Keep focus after filtering", status: "done", change: "updated",
                  owner: "Agent", evidence: "2 picker tests passed on macOS",
                  verified: ["Code", "Tests"] }
            ] },
            { title: "Release verification", items: [
                { key: "picker-dialog", title: "Verify offline on Linux", status: "blocked", change: "new",
                  owner: "You", remaining: "The field dataset needs approval for testing.",
                  next: "Choose a dataset in the conversation" },
                { key: "picker-docs", title: "Update the release checklist", status: "done", change: "new",
                  owner: "Agent", evidence: "Smoke commands and the offline gate are recorded.",
                  verified: ["Code"] }
            ] }
        ]
    })

    readonly property string accountName: "Tess Wayfern"
    readonly property string atlasPrompt: "Map the first offline field note in Cinder Trail, from choosing a saved trail to saving an observation."
    readonly property string datasetQuestion: "Which dataset should I use for the Linux offline check?"

    readonly property var machines: ["This Mac", "Linux · cinder-build"]

    // Agent Workspace: models and permission modes in the composer toolbar.
    readonly property var models: ["Codex · GPT-5.6 Luna", "Codex · GPT-5.6 Sol", "Claude · Opus 5.5",
                                   "Claude · Sonnet 5.5"]
    readonly property var efforts: ["Light", "Medium", "High", "Extra high", "Maximum"]
    readonly property var permissions: ["Workspace", "Read only", "Full access"]

    // The composer's Mode menu, as FaifoCode desktop lists it; keys 1–3 choose.
    readonly property var permissionModes: [
        { label: "Read only", icon: "lock", elevated: false,
          description: "Inspect files; stays in plan mode" },
        { label: "Workspace", icon: "folder", elevated: false,
          description: "Edit project files; asks before commands" },
        { label: "Full access", icon: "shield", elevated: true,
          description: "Skip permission prompts" }
    ]

    // Model & context: providers, their captions and models. KétRouter is not available yet.
    readonly property var providers: [
        { id: "codex", label: "Codex", caption: "Codex is ready. Claude and Cursor are available." },
        { id: "claude", label: "Claude", caption: "Claude uses the local Agent SDK sidecar." },
        { id: "cursor", label: "Cursor", caption: "Cursor lists models from the installed CLI (`agent models`)." },
        { id: "ketrouter", label: "KétRouter", caption: "KétRouter is not available yet." }
    ]
    readonly property var providerModels: ({
        codex: [
            { name: "GPT-5.6 Luna", description: "Fast frontier model for everyday coding", isDefault: true },
            { name: "GPT-5.6 Sol", description: "Deeper reasoning for long, multi-step tasks" },
            { name: "GPT-5.6 Mini", description: "Quick edits and small questions" }
        ],
        claude: [
            { name: "Default (recommended)", short: "Sonnet 5.5", description: "Sonnet 5.5 · Efficient for routine tasks", isDefault: true },
            { name: "Opus 5.5", description: "For complex work and everyday tasks" },
            { name: "Fable 5.1", description: "For your toughest challenges" }
        ],
        cursor: [
            { name: "Auto", description: "Cursor picks a model for each request", isDefault: true },
            { name: "Composer 2", description: "Cursor's own coding model" }
        ],
        ketrouter: []
    })
    // Auto-compact thresholds; 1M exceeds the 500k capacity, so it is unavailable.
    readonly property var compactChoices: [
        { label: "Auto", tokens: 0 }, { label: "272k", tokens: 272000 },
        { label: "500k", tokens: 500000 }, { label: "1M", tokens: 1000000 }, { label: "Custom", tokens: -1 }
    ]

    readonly property var suggestions: [
        { title: "Explain this repository", caption: "Architecture, modules and entry points",
          icon: "layers" },
        { title: "Review my changes", caption: "3 files changed on develop", icon: "compare" },
        { title: "Design a new screen", caption: "Start an Atlas from a prompt", icon: "palette" },
        { title: "Fix the failing tests", caption: "ctest reports 2 failures", icon: "terminal" }
    ]

    readonly property string activityAnswer:
        "## Trail picker changes are ready to review\n\n"
        + "Filtering keeps focus on the results. The selected trail stays open until you choose another one.\n\n"
        + "The changes below cover the list, its row component, and the release checklist."

    readonly property string runningAnswer:
        "The first frame waits for the offline trail index. I’m measuring how much time we recover "
        + "if the picker opens with cached trails and refreshes the index in the background.\n\n"
        + "```cpp\nauto trails = trailStore.cachedTrails();\nshowTrailPicker(trails);\n"
        + "trailStore.refreshIndexAsync();\n```"

    readonly property var changedFiles: [
        { name: "TrailList.qml", path: "src/trails", added: 4, removed: 1, diff: sampleDiff },
        { name: "TrailRow.qml", path: "src/trails", added: 1, removed: 1,
          diff: "@@ -11,3 +11,3 @@ TrailRow\n     required property string title\n-    activeFocusOnTab: true\n+    activeFocusOnTab: visible && enabled\n     Accessible.name: title\n" },
        { name: "release-checklist.md", path: "docs", added: 1, removed: 0,
          diff: "@@ -7,2 +7,3 @@ Release checks\n - [x] Trail picker tests on macOS\n+- [ ] Offline smoke test on Linux\n - [ ] Approve the release build\n" }
    ]

    readonly property var stagedFiles: [
        { name: "offline-tests.cpp", path: "tests", added: 1, removed: 1,
          diff: "@@ -30,3 +30,3 @@ PickerTests::restoresCachedTrails\n     const auto trails = store.cachedTrails();\n-    QVERIFY(!trails.empty());\n+    QCOMPARE(trails.size(), 3);\n }\n" }
    ]

    // Every file with fixture content, by name, for the editor and the content pane.
    readonly property var sources: ({
        "TrailList.qml": trailList,
        "TrailRow.qml": trailRow,
        "TrailStore.h": trailStoreHeader,
        "TrailStore.cpp": trailStoreSource,
        "offline-tests.cpp": offlineTests,
        "CMakeLists.txt": cmakeLists,
        "README.md": readme,
        "release-checklist.md": releaseChecklist,
        "design-system.md": designSystem
    })

    // The worktree's Git status for Source Control: the agent's changes above, more edits,
    // new and deleted files, and the staged files. `status` is M by default.
    readonly property var gitChanges: changedFiles.concat([
        { name: "TrailStore.cpp", path: "src/trails", added: 14, removed: 3,
          diff: "@@ -63,9 +63,20 @@ void TrailStore::refreshIndexAsync()\n void TrailStore::applyRefresh(std::vector<Trail> trails) {\n+    // Keep the offline mark of trails whose tiles are already stored.\n+    for (Trail& fresh : trails) {\n+        const auto cached = std::find_if(trails_.cbegin(), trails_.cend(),\n+                                         [&fresh](const Trail& t) { return t.id == fresh.id; });\n+        if (cached != trails_.cend())\n+            fresh.offline = fresh.offline || cached->offline;\n+    }\n     trails_ = std::move(trails);\n" },
        { name: "TrailIndex.cpp", path: "src/trails", status: "U", added: 58, removed: 0,
          diff: "@@ -0,0 +1,6 @@\n+// SPDX-License-Identifier: MPL-2.0\n+#include \"TrailIndex.h\"\n+\n+namespace cinder {\n+\n+std::vector<Trail> TrailIndex::readCached() const { return load(cachePath()); }\n" },
        { name: "TrailIndex.h", path: "src/trails", status: "U", added: 31, removed: 0,
          diff: "@@ -0,0 +1,4 @@\n+// SPDX-License-Identifier: MPL-2.0\n+#pragma once\n+\n+class TrailIndex;\n" },
        { name: "SyncQueue.cpp", path: "src/sync", added: 6, removed: 2,
          diff: "@@ -40,6 +40,10 @@ void SyncQueue::flush()\n-    if (!online_)\n-        return;\n+    if (!online_) {\n+        emit waiting(pending_.size());\n+        return;\n+    }\n" },
        { name: "README.md", path: "", added: 9, removed: 1,
          diff: "@@ -12,3 +12,11 @@ Build\n-Qt 6.6 or later is required.\n+Qt 6.8 or later with Quick, Positioning and Sql is required.\n+\n+## Offline use\n" },
        { name: "seed_dataset.py", path: "tools", status: "D", added: 0, removed: 42,
          diff: "@@ -1,4 +0,0 @@\n-#!/usr/bin/env python3\n-\"\"\"Seed the old trail dataset.\"\"\"\n-import json\n-import sys\n" }
    ])
    readonly property var gitStaged: stagedFiles.concat([
        { name: "ember-ridge.gpx", path: "tests/fixtures", status: "A", added: 120, removed: 0,
          diff: "@@ -0,0 +1,3 @@\n+<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n+<gpx version=\"1.1\" creator=\"Cinder Trail\">\n+  <trk><name>Ember Ridge Loop</name>\n" },
        { name: "Dependencies.cmake", path: "cmake", added: 2, removed: 2,
          diff: "@@ -3,4 +3,4 @@\n-find_package(Qt6 6.6 REQUIRED)\n+find_package(Qt6 6.8 REQUIRED)\n" }
    ])

    readonly property string sampleDiff:
        "@@ -14,5 +14,8 @@ TrailList.qml\n"
        + "     TrailFilter {\n         id: filter\n         width: parent.width\n"
        + "-        onAccepted: trailList.currentIndex = 0\n"
        + "+        onAccepted: {\n"
        + "+            trailList.currentIndex = 0\n"
        + "+            trailList.forceActiveFocus()\n"
        + "+        }\n"
        + "     }\n"

    // The explorer (a conversation's Editor view, and the editor in FaifoCode): the worktree's
    // folders and files in tree order. `path` is a file's folder; `status` its Git change.
    readonly property var explorer: [
        { name: "cinder-trail", folder: true, depth: 0, open: true, root: true },
        { name: ".github", folder: true, depth: 1, open: false },
        { name: "workflows", folder: true, depth: 2, open: false },
        { name: "ci.yml", depth: 3, path: ".github/workflows" },
        { name: "release.yml", depth: 3, path: ".github/workflows" },
        { name: "assets", folder: true, depth: 1, open: false },
        { name: "icons", folder: true, depth: 2, open: false },
        { name: "trail.svg", depth: 3, path: "assets/icons" },
        { name: "note.svg", depth: 3, path: "assets/icons" },
        { name: "offline.svg", depth: 3, path: "assets/icons" },
        { name: "maps", folder: true, depth: 2, open: false },
        { name: "ember-ridge.mbtiles", depth: 3, path: "assets/maps" },
        { name: "build", folder: true, depth: 1, open: false, ignored: true },
        { name: "cmake", folder: true, depth: 1, open: false },
        { name: "Dependencies.cmake", depth: 2, path: "cmake" },
        { name: "Packaging.cmake", depth: 2, path: "cmake" },
        { name: "Warnings.cmake", depth: 2, path: "cmake" },
        { name: "docs", folder: true, depth: 1, open: true },
        { name: "decisions", folder: true, depth: 2, open: false },
        { name: "0001-offline-first.md", depth: 3, path: "docs/decisions" },
        { name: "0002-trail-index.md", depth: 3, path: "docs/decisions" },
        { name: "architecture.md", depth: 2, path: "docs" },
        { name: "design-system.md", depth: 2, path: "docs" },
        { name: "licensing.md", depth: 2, path: "docs" },
        { name: "release-checklist.md", depth: 2, status: "M", path: "docs" },
        { name: "src", folder: true, depth: 1, open: true },
        { name: "app", folder: true, depth: 2, open: false },
        { name: "Application.cpp", depth: 3, path: "src/app" },
        { name: "Application.h", depth: 3, path: "src/app" },
        { name: "main.cpp", depth: 3, path: "src/app" },
        { name: "journal", folder: true, depth: 2, open: false },
        { name: "FieldNote.cpp", depth: 3, path: "src/journal" },
        { name: "FieldNote.h", depth: 3, path: "src/journal" },
        { name: "JournalStore.cpp", depth: 3, path: "src/journal" },
        { name: "JournalStore.h", depth: 3, path: "src/journal" },
        { name: "sync", folder: true, depth: 2, open: false },
        { name: "SyncQueue.cpp", depth: 3, status: "M", path: "src/sync" },
        { name: "SyncQueue.h", depth: 3, path: "src/sync" },
        { name: "trails", folder: true, depth: 2, open: true },
        { name: "TrailFilter.qml", depth: 3, path: "src/trails" },
        { name: "TrailIndex.cpp", depth: 3, status: "U", path: "src/trails" },
        { name: "TrailIndex.h", depth: 3, status: "U", path: "src/trails" },
        { name: "TrailList.qml", depth: 3, status: "M", path: "src/trails" },
        { name: "TrailRow.qml", depth: 3, status: "M", path: "src/trails" },
        { name: "TrailStore.cpp", depth: 3, status: "M", path: "src/trails" },
        { name: "TrailStore.h", depth: 3, path: "src/trails" },
        { name: "ui", folder: true, depth: 2, open: false },
        { name: "MapView.qml", depth: 3, path: "src/ui" },
        { name: "Theme.qml", depth: 3, path: "src/ui" },
        { name: "Toolbar.qml", depth: 3, path: "src/ui" },
        { name: "tests", folder: true, depth: 1, open: true },
        { name: "fixtures", folder: true, depth: 2, open: false },
        { name: "ember-ridge.gpx", depth: 3, status: "A", path: "tests/fixtures" },
        { name: "trails.json", depth: 3, path: "tests/fixtures" },
        { name: "CMakeLists.txt", depth: 2, path: "tests" },
        { name: "offline-tests.cpp", depth: 2, status: "M", path: "tests" },
        { name: "picker-tests.cpp", depth: 2, path: "tests" },
        { name: "tools", folder: true, depth: 1, open: false },
        { name: "import_gpx.py", depth: 2, path: "tools" },
        { name: ".clang-format", depth: 1, path: "" },
        { name: ".gitignore", depth: 1, path: "" },
        { name: "CMakeLists.txt", depth: 1, path: "" },
        { name: "CMakePresets.json", depth: 1, path: "" },
        { name: "LICENSE", depth: 1, path: "" },
        { name: "README.md", depth: 1, status: "M", path: "" }
    ]

    // Worktree files the editor opens with their content. Template strings keep them readable.
    readonly property string trailList: `// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CinderTrail

// The trail picker: a filter field above the saved trails. Arrow keys move through the
// list, Return opens the highlighted trail, and the list keeps working offline from the
// cached index while a refresh runs in the background.
Item {
    id: picker

    required property var trailStore
    property string emptyText: qsTr("No saved trails match")
    readonly property int count: trailList.count

    signal trailOpened(string trailId)
    signal refreshRequested()

    function openCurrent() {
        if (trailList.currentIndex < 0)
            return
        const trail = trailList.model[trailList.currentIndex]
        picker.trailOpened(trail.id)
    }

    Keys.onPressed: event => {
        if (event.key === Qt.Key_F5) {
            picker.refreshRequested()
            event.accepted = true
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 8

        TrailFilter {
            id: filter
            Layout.fillWidth: true
            placeholderText: qsTr("Filter trails")
            onAccepted: {
                trailList.currentIndex = 0
                trailList.forceActiveFocus()
            }
            Keys.onDownPressed: trailList.forceActiveFocus()
        }

        RowLayout {
            Layout.fillWidth: true
            visible: picker.trailStore.refreshing
            spacing: 6

            BusyIndicator {
                running: parent.visible
                Layout.preferredWidth: 16
                Layout.preferredHeight: 16
            }
            Label {
                text: qsTr("Updating the trail index…")
                color: palette.placeholderText
                Layout.fillWidth: true
            }
        }

        ListView {
            id: trailList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            focus: true
            keyNavigationWraps: false
            highlightMoveDuration: 0
            model: picker.trailStore.filter(filter.text)
            section.property: "region"
            section.criteria: ViewSection.FullString

            section.delegate: Label {
                required property string section
                width: ListView.view.width
                topPadding: 12
                bottomPadding: 4
                text: section
                font.bold: true
                color: palette.placeholderText
            }

            delegate: TrailRow {
                required property int index
                width: ListView.view.width
                highlighted: ListView.isCurrentItem
                onActivated: picker.trailOpened(trailId)
                onPressAndHold: contextMenu.popup()
            }

            Keys.onReturnPressed: picker.openCurrent()
            Keys.onEnterPressed: picker.openCurrent()
            Keys.onUpPressed: event => {
                if (currentIndex === 0)
                    filter.forceActiveFocus()
                else
                    event.accepted = false
            }

            Label {
                anchors.centerIn: parent
                visible: trailList.count === 0 && !picker.trailStore.refreshing
                text: picker.emptyText
                color: palette.placeholderText
            }

            ScrollBar.vertical: ScrollBar {}
        }
    }

    Menu {
        id: contextMenu
        MenuItem { text: qsTr("Open"); onTriggered: picker.openCurrent() }
        MenuItem { text: qsTr("Refresh index"); onTriggered: picker.refreshRequested() }
    }
}
`

    readonly property string trailRow: `// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// One saved trail: its name, the distance and climb, and a mark when its map tiles are
// stored for offline use.
ItemDelegate {
    id: row

    required property string trailId
    required property string title
    required property real distanceKm
    required property int climbMetres
    required property bool offline

    signal activated()

    text: title
    activeFocusOnTab: visible && enabled
    Accessible.name: title
    Accessible.description: summary.text
    onClicked: row.activated()

    contentItem: RowLayout {
        spacing: 10

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            Label {
                Layout.fillWidth: true
                text: row.title
                elide: Text.ElideRight
                font.weight: row.highlighted ? Font.DemiBold : Font.Normal
            }
            Label {
                id: summary
                Layout.fillWidth: true
                text: qsTr("%1 km · %2 m climb")
                          .arg(row.distanceKm.toLocaleString(Qt.locale(), "f", 1))
                          .arg(row.climbMetres)
                color: palette.placeholderText
                font.pixelSize: 12
            }
        }

        Label {
            visible: row.offline
            text: qsTr("Offline")
            color: palette.highlight
            font.pixelSize: 11
        }
    }
}
`

    readonly property string trailStoreHeader: `// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "TrailIndex.h"

#include <QFutureWatcher>
#include <QObject>
#include <QVariantList>

#include <memory>
#include <vector>

namespace cinder {

struct Trail {
    QString id;
    QString title;
    QString region;
    double distanceKm = 0;
    int climbMetres = 0;
    bool offline = false;
};

// The saved trails: read from the cached index at once, then refreshed in the background.
// Filtering never waits for the refresh.
class TrailStore final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool refreshing READ isRefreshing NOTIFY refreshingChanged)

  public:
    explicit TrailStore(std::unique_ptr<TrailIndex> index, QObject* parent = nullptr);
    ~TrailStore() override;

    [[nodiscard]] std::vector<Trail> cachedTrails() const;
    [[nodiscard]] bool isRefreshing() const { return refreshing_; }

    Q_INVOKABLE QVariantList filter(const QString& text) const;
    Q_INVOKABLE void refreshIndexAsync();

  signals:
    void refreshingChanged();
    void trailsChanged();
    void refreshFailed(const QString& reason);

  private:
    void applyRefresh(std::vector<Trail> trails);

    std::unique_ptr<TrailIndex> index_;
    std::vector<Trail> trails_;
    QFutureWatcher<std::vector<Trail>> refresh_;
    bool refreshing_ = false;
};

} // namespace cinder
`

    readonly property string trailStoreSource: `// SPDX-License-Identifier: MPL-2.0
#include "TrailStore.h"

#include <QtConcurrent>

#include <algorithm>

namespace cinder {
namespace {

bool matches(const Trail& trail, const QString& text) {
    if (text.isEmpty())
        return true;
    return trail.title.contains(text, Qt::CaseInsensitive) ||
           trail.region.contains(text, Qt::CaseInsensitive);
}

QVariantMap toVariant(const Trail& trail) {
    return {{QStringLiteral("trailId"), trail.id},
            {QStringLiteral("title"), trail.title},
            {QStringLiteral("region"), trail.region},
            {QStringLiteral("distanceKm"), trail.distanceKm},
            {QStringLiteral("climbMetres"), trail.climbMetres},
            {QStringLiteral("offline"), trail.offline}};
}

} // namespace

TrailStore::TrailStore(std::unique_ptr<TrailIndex> index, QObject* parent)
    : QObject(parent), index_(std::move(index)), trails_(index_->readCached()) {
    connect(&refresh_, &QFutureWatcher<std::vector<Trail>>::finished, this, [this] {
        refreshing_ = false;
        emit refreshingChanged();
        if (refresh_.future().isValid() && refresh_.future().resultCount() > 0) {
            applyRefresh(refresh_.result());
        } else {
            emit refreshFailed(tr("The trail index could not be refreshed."));
        }
    });
}

TrailStore::~TrailStore() {
    refresh_.cancel();
    refresh_.waitForFinished();
}

std::vector<Trail> TrailStore::cachedTrails() const { return trails_; }

QVariantList TrailStore::filter(const QString& text) const {
    QVariantList result;
    for (const Trail& trail : trails_) {
        if (matches(trail, text.trimmed()))
            result.append(toVariant(trail));
    }
    return result;
}

void TrailStore::refreshIndexAsync() {
    if (refreshing_)
        return;
    refreshing_ = true;
    emit refreshingChanged();
    TrailIndex* index = index_.get();
    refresh_.setFuture(QtConcurrent::run([index] { return index->readFresh(); }));
}

void TrailStore::applyRefresh(std::vector<Trail> trails) {
    // Keep the offline mark of trails whose tiles are already stored.
    for (Trail& fresh : trails) {
        const auto cached = std::find_if(trails_.cbegin(), trails_.cend(),
                                         [&fresh](const Trail& t) { return t.id == fresh.id; });
        if (cached != trails_.cend())
            fresh.offline = fresh.offline || cached->offline;
    }
    std::sort(trails.begin(), trails.end(), [](const Trail& a, const Trail& b) {
        return a.region == b.region ? a.title < b.title : a.region < b.region;
    });
    trails_ = std::move(trails);
    index_->writeCached(trails_);
    emit trailsChanged();
}

} // namespace cinder
`

    readonly property string offlineTests: `// SPDX-License-Identifier: MPL-2.0
#include "journal/JournalStore.h"
#include "trails/TrailStore.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace cinder;

namespace {

class FakeIndex final : public TrailIndex {
  public:
    std::vector<Trail> cached;
    std::vector<Trail> fresh;
    bool online = false;

    std::vector<Trail> readCached() const override { return cached; }
    std::vector<Trail> readFresh() const override {
        if (!online)
            throw IndexUnavailable();
        return fresh;
    }
    void writeCached(const std::vector<Trail>& trails) override { cached = trails; }
};

std::vector<Trail> sampleTrails() {
    return {{"ember", "Ember Ridge Loop", "North", 12.4, 610, true},
            {"ash", "Ash Creek", "North", 6.1, 180, false},
            {"basalt", "Basalt Steps", "South", 9.8, 420, true}};
}

} // namespace

class PickerTests final : public QObject {
    Q_OBJECT

  private slots:
    void restoresCachedTrails() {
        auto index = std::make_unique<FakeIndex>();
        index->cached = sampleTrails();
        TrailStore store(std::move(index));
        const auto trails = store.cachedTrails();
        QCOMPARE(trails.size(), 3);
    }

    void filtersWithoutWaitingForTheRefresh() {
        auto index = std::make_unique<FakeIndex>();
        index->cached = sampleTrails();
        TrailStore store(std::move(index));
        store.refreshIndexAsync();
        QVERIFY(store.isRefreshing());
        QCOMPARE(store.filter(QStringLiteral("ridge")).size(), 1);
    }

    void keepsCachedTrailsWhenOffline() {
        auto index = std::make_unique<FakeIndex>();
        index->cached = sampleTrails();
        TrailStore store(std::move(index));
        QSignalSpy failed(&store, &TrailStore::refreshFailed);
        store.refreshIndexAsync();
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(store.cachedTrails().size(), 3);
    }

    void savesAFieldNoteOffline() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        JournalStore journal(directory.path());
        const auto note = journal.add(QStringLiteral("ember"), QStringLiteral("Snow above 1800 m"));
        QVERIFY(note.has_value());

        JournalStore reopened(directory.path());
        QCOMPARE(reopened.notesFor(QStringLiteral("ember")).size(), 1);
    }
};

QTEST_GUILESS_MAIN(PickerTests)
#include "offline-tests.moc"
`

    readonly property string cmakeLists: `cmake_minimum_required(VERSION 3.24)
project(CinderTrail VERSION 1.4.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

include(cmake/Dependencies.cmake)
include(cmake/Warnings.cmake)

find_package(Qt6 6.8 REQUIRED COMPONENTS Concurrent Core Gui Positioning Qml Quick QuickControls2 Sql)
qt_standard_project_setup(REQUIRES 6.8)

qt_add_executable(cinder_trail
    src/app/main.cpp
    src/app/Application.cpp
    src/journal/FieldNote.cpp
    src/journal/JournalStore.cpp
    src/sync/SyncQueue.cpp
    src/trails/TrailIndex.cpp
    src/trails/TrailStore.cpp
)

qt_add_qml_module(cinder_trail
    URI CinderTrail
    QML_FILES
        src/trails/TrailFilter.qml
        src/trails/TrailList.qml
        src/trails/TrailRow.qml
        src/ui/MapView.qml
        src/ui/Theme.qml
        src/ui/Toolbar.qml
)

target_include_directories(cinder_trail PRIVATE src)
target_link_libraries(cinder_trail PRIVATE
    Qt6::Concurrent Qt6::Positioning Qt6::Quick Qt6::QuickControls2 Qt6::Sql)
cinder_trail_warnings(cinder_trail)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()

include(cmake/Packaging.cmake)
`

    readonly property string readme: `# Cinder Trail

Cinder Trail is a field journal for hikers: pick a saved trail, follow it on the map, and
write field notes that stay on the device until the network is back.

## Build

\`\`\`sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
\`\`\`

Qt 6.8 or later with Quick, Positioning and Sql is required.

## Offline use

Trails whose map tiles are stored show **Offline** in the picker. Notes written offline go
to a local queue and are sent in order when the device reconnects. See
\`docs/decisions/0001-offline-first.md\`.

## Layout

| Folder | Contents |
| --- | --- |
| \`src/trails\` | The trail picker, index and store |
| \`src/journal\` | Field notes and their storage |
| \`src/sync\` | The queue that sends notes when online |
| \`tests\` | Unit tests and the GPX fixtures |
`

    readonly property string releaseChecklist:
        "# Cinder Trail 1.4 · release checklist\n\n"
        + "The field journal should open a saved trail and record an observation with the network turned off.\n\n"
        + "## Release checks\n\n"
        + "- [x] Trail picker tests on macOS\n"
        + "- [ ] Offline smoke test on Linux\n"
        + "- [ ] Approve the release build\n\n"
        + "## Offline smoke test\n\n"
        + "Use the approved dataset. Disable Wi-Fi, open **Ember Ridge Loop**, and add a field note. "
        + "Restart the app and confirm the note reappears before reconnecting.\n\n"
        + "```sh\nctest --test-dir build -R 'trail_picker|offline_journal' --output-on-failure\n```\n\n"
        + "> Record the dataset and build number in the work report before approving the release."

    readonly property string designSystem:
        "# Design system\n\nFaifoCode uses **Két Design System** through the Két Qt kit.\n\n"
        + "- Colours come only from tokens.\n- Product metrics live in `faifo::Profile`.\n"
        + "- Every component has a Qt Widgets and a Qt Quick twin.\n\n"
        + "## Code samples\n\nSyntax colours follow the fence's language.\n\n"
        + "```qml\n// A row in the worktree list.\nItem {\n    id: row\n    property bool selected: false\n"
        + "    height: 32\n    Text { text: qsTr(\"Agent working\"); color: theme.success }\n}\n```\n\n"
        + "```cpp\n#include <QString>\n\n/* Profile overrides\n   for the mock. */\n"
        + "faifo::Profile profile = faifo::Profile::ketPlus();\nprofile.codePixels = 14;\n"
        + "if (profile.monoFamily().isEmpty())\n    return 1;\n```\n\n"
        + "```sh\n# Build and capture the mock.\ncmake --build build/mock --parallel 8\n"
        + "FaifoCodeMock --screen=editor --state=markdown --dark --screenshot=\"$OUT/md.png\"\n```\n\n"
        + "```json\n{\n  \"name\": \"ket-qt\",\n  \"version\": \"0.4.0\",\n  \"private\": false\n}\n```\n\n"
        + "## Diagrams\n\nA Mermaid fence shows its source; switch it to Mermaid for the diagram, "
        + "and click the diagram to open it in the image viewer.\n\n"
        + "```mermaid\n" + mermaid.agentTurn + "\n```\n"

    // Repository & worktree picker.
    readonly property var pickerRepositories: [
        { name: "cinder-trail", count: 2, worktrees: [
            { branch: "develop", main: true, path: "/workspace/cinder-trail" },
            { branch: "fix/trail-picker", path: "/workspace/cinder-trail-picker" }] },
        { name: "cinder-trail-lab", count: 3, agent: true, worktrees: [
            { branch: "main", main: true, path: "/workspace/cinder-trail-lab" },
            { branch: "feat/sample-preview-pilot", path: "/workspace/cinder-trail-lab-pilot" },
            { branch: "fix/sync-timeout", path: "/workspace/cinder-trail-lab-relay" }] },
        { name: "cinder-trail-mobile", count: 2, worktrees: [
            { branch: "develop", main: true, path: "/workspace/cinder-trail-mobile" },
            { branch: "feat/question-sheet", path: "/workspace/cinder-trail-mobile-questions" }] },
        { name: "cinder-trail-notes", count: 1, worktrees: [
            { branch: "develop", main: true, path: "/workspace/cinder-trail-notes" }] },
        { name: "cinder-trail-maps", count: 1, worktrees: [
            { branch: "main", main: true, path: "/workspace/cinder-trail-maps" }] }
    ]

    // Quick search (Spotlight).
    readonly property var spotlightGroups: [
        // A file opens in the current conversation's Editor view.
        { title: "Files", items: [
            { id: "file:rail", title: "TrailList.qml", detail: "src/trails",
              iconName: "file-code", screen: "workspace" },
            { id: "file:worktree", title: "TrailRow.qml", detail: "src/trails",
              iconName: "file-code", screen: "workspace" },
            { id: "file:readme", title: "README.md", detail: "cinder-trail", iconName: "file",
              screen: "workspace" }] },
        { title: "Conversations", items: [
            { id: "chat:2035", title: "Trail picker focus", detail: "@agent/2035 · cinder-trail",
              iconName: "bot", screen: "workspace" },
            { id: "chat:9410", title: "Profile cold start", detail: "@agent/9410 · develop",
              iconName: "bot", screen: "workspace" }] },
        { title: "Atlases", items: [
            { id: "atlas:onboarding", title: "First field entry", detail: atlasSummary,
              iconName: "layers", screen: "atlas" }] },
        { title: "Commands", items: [
            { id: "flow:attention", title: "Attention", detail: "What waits for you", iconName: "view-list" },
            { id: "flow:worktrees", title: "Worktrees", detail: "Size, pull request and cleanup", iconName: "folder" },
            { id: "flow:new-worktree", title: "New worktree", detail: "With the repository's setup", iconName: "branch" },
            { id: "flow:setup", title: "Worktree setup", detail: "Settings", iconName: "settings" },
            { id: "flow:history", title: "Turn history", detail: "Go back to before a turn", iconName: "restore" },
            { id: "go:settings", title: "Open Settings", detail: "⌘ ,", iconName: "settings",
              screen: "settings" },
            { id: "go:connections", title: "Connect a phone", detail: "Connections",
              iconName: "display", screen: "connections" }] }
    ]

    // Background tasks above the composer.
    readonly property var backgroundTasks: [
        { title: "Profile the trail index", meta: "cinder-build · 2m 14s", kindIcon: "terminal", current: true,
          status: FaifoTheme.TaskStatus.Running },
        { title: "Review the picker diff", meta: "@agent/4583 · completed in 48s", kindIcon: "bot",
          status: FaifoTheme.TaskStatus.Completed },
        { title: "Offline smoke test", meta: "Waiting for the field dataset", kindIcon: "terminal",
          status: FaifoTheme.TaskStatus.Failed }
    ]

    // ADR 0127 §7a: @agent/8213 ended its turn on a managed job it still owns. Each
    // workspace/job-* state is one moment of that job; the sidebar row, the
    // turn's last line and the task bar read it (Main.jobFor), with the kit's WaitingOnTask
    // and TaskNeedsAttention statuses.
    readonly property string jobOwner: "8213"
    readonly property string jobTitle: "Large library picker check"
    readonly property var jobStates: ({
        "job-running": {
            status: FaifoTheme.ConversationStatus.WaitingOnTask, label: "Waiting on job", tone: FaifoTheme.BadgeTone.Info,
            hint: "Waiting on 1 background job\n" + jobTitle + " · running 3m 14s",
            line: "waiting on 1 background job · running 3m 14s", action: "Show job",
            tasks: [{ title: jobTitle, meta: "Shell · 3m 14s · @agent/8213 wakes when it ends",
                      kindIcon: "terminal", current: true, status: FaifoTheme.TaskStatus.Running }],
            detail: { id: jobId, state: "Running", tone: FaifoTheme.BadgeTone.Accent, command: jobCommand,
                facts: [["Started", "3m 14s ago by @agent/8213"], ["Timeout", "30m · stops in 26m 46s"],
                        ["Cleanup", "Process group · contained"], ["When it ends", "@agent/8213 wakes and gets its result"]],
                output: jobOutput + "\nRUN    scrollToLastTrail (200 trails)", footer: "Output read · refreshes every 2 s", actions: ["Stop task"] } },
        "job-queued": {
            status: FaifoTheme.ConversationStatus.WaitingOnTask, label: "Waiting on job", tone: FaifoTheme.BadgeTone.Info,
            hint: "1 background job queued\n" + jobTitle + " · 4 of 4 slots held",
            line: "1 background job queued · 4 of 4 slots held", action: "Show job",
            tasks: [{ title: jobTitle, meta: "Queued 2m 05s · 4 of 4 slots held · @agent/8213 was told",
                      kindIcon: "terminal", current: true, status: FaifoTheme.TaskStatus.Running }],
            detail: { id: jobId, state: "Queued", tone: FaifoTheme.BadgeTone.Info, command: jobCommand,
                facts: [["Queued", "2m 05s ago by @agent/8213 · not started"],
                        ["Why", "Its root holds all 4 execution slots; it starts when one ends"],
                        ["Slots held by", "Profile the trail index (running 12m) · Offline smoke test (running 9m) · "
                                          + "Index the bundled dataset (running 7m) · Measure the first frame (stopping)"],
                        ["Timeout", "30m from creation · 27m 55s left"],
                        ["Agent", "@agent/8213 was told it is still queued, and why"]],
                output: "", footer: "Starts when a slot frees", actions: ["Stop task"] } },
        // Only the user can acknowledge cleanup, so this one waits for the user.
        "job-attention": {
            status: FaifoTheme.ConversationStatus.TaskNeedsAttention, label: "Needs attention", tone: FaifoTheme.BadgeTone.Warning,
            hint: "1 background job needs attention\n" + jobTitle + " · cleanup unverified",
            line: "1 background job needs attention · cleanup unverified", action: "Show job",
            tasks: [{ title: jobTitle, meta: "Cleanup unverified · check its processes, then acknowledge",
                      kindIcon: "terminal", current: true, status: FaifoTheme.TaskStatus.Stopping }],
            detail: { id: jobId, state: "Needs attention", tone: FaifoTheme.BadgeTone.Warning, command: jobCommand,
                banner: { title: "Cleanup unverified",
                          message: "The job stopped, but FaifoCode could not verify that its processes ended. "
                                   + "Check for ctest and trail_picker_large, then acknowledge. Only you can do this." },
                facts: [["Ended", "Root exit code 0 · cleanup remains unverified"],
                        ["Limits", "Still holds 1 of 4 slots until cleanup is acknowledged"],
                        ["Agent", "@agent/8213 was told and will not start it again"]],
                output: jobOutput + "\nPASS   scrollToLastTrail (200 trails)       455 ms\n100% tests passed, 0 tests failed out of 1",
                footer: "Output read", actions: ["Retry cleanup", "I checked it"] } },
        // The job ended and woke its owner: the wake turn is an ordinary running turn.
        "job-woke": {
            status: FaifoTheme.ConversationStatus.Working, label: "Working", tone: FaifoTheme.BadgeTone.Accent,
            hint: "Working\nWoken by " + jobTitle + " · completed in 6m 40s",
            line: "waited 6m 40s on 1 background job", action: "",
            tasks: [{ title: jobTitle, meta: "Completed in 6m 40s",
                      kindIcon: "terminal", status: FaifoTheme.TaskStatus.Completed }],
            detail: { id: jobId, state: "Completed", tone: FaifoTheme.BadgeTone.Success, command: jobCommand,
                facts: [["Ended", "Completed in 6m 40s · exit code 0"],
                        ["Cleanup", "Process group · verified"],
                        ["Follow-up", "Delivered: woke @agent/8213"]],
                output: jobOutput + "\nPASS   scrollToLastTrail (200 trails)       455 ms\n100% tests passed, 0 tests failed out of 1",
                footer: "Output read", actions: ["Dismiss"] } }
    })
    readonly property string jobId: "bt-7f3a2c"
    readonly property string jobCommand: "ctest --test-dir build -R trail_picker_large --output-on-failure"
    readonly property string jobOutput: "Test project /workspace/cinder-trail/build\n"
        + "    Start 42: trail_picker_large\n"
        + "Loading 200 trails from fixtures/large-library.json\n"
        + "PASS   filterKeepsFocus (200 trails)        412 ms\n"
        + "PASS   openSelectedTrail (200 trails)       388 ms"

    // Atlas builder.
    readonly property var atlasFlows: [
        {
            title: "Record a field note",
            summary: "Choose a saved trail, log an observation and confirm it is stored.",
            nodes: [
                { kind: "trails", title: "Saved trails", heading: "Choose a trail", context: "Offline library",
                  icon: "download", role: "Start", transition: "Open" },
                { kind: "note", title: "Field editor", heading: "New observation", context: "Offline mode",
                  icon: "wifi-off", role: "Input", transition: "Save" },
                { kind: "receipt", title: "Local receipt", heading: "Observation saved", context: "Field journal",
                  icon: "file-text", role: "End", status: "Saved on device",
                  detail: "Queued until you reconnect.", action: "Review sync" }
            ]
        },
        {
            title: "Sync after the hike",
            summary: "Review the local queue and confirm the note uploaded.",
            nodes: [
                { kind: "queue", title: "Sync queue", heading: "Ready to sync", context: "Back online",
                  icon: "clock", role: "Start", transition: "Sync" },
                { kind: "synced", title: "Sync receipt", heading: "Observation synced", context: "Field journal",
                  icon: "check", role: "End", status: "Up to date",
                  detail: "Available on your other devices.", action: "Back to trails" }
            ]
        }
    ]
    readonly property string atlasSummary: atlasFlows.reduce((total, flow) => total + flow.nodes.length, 0)
                                           + " screens · " + atlasFlows.length + " flows"

    // FaifoTerm sample output (mockups/terminal/demo/demo.sh): spans of [text, role],
    // where the role names a token colour; "" is text-main.
    readonly property var terminalLines: [
        [["$ ", "muted"], ["git status --short --branch", ""]],
        [["## develop", "success"], ["...origin/develop", "muted"]],
        [[" M", "danger"], [" src/trails/TrailList.qml", ""]],
        [[" M", "danger"], [" src/trails/TrailRow.qml", ""]],
        [[" M", "danger"], [" docs/release-checklist.md", ""]],
        [["M ", "success"], [" tests/offline-tests.cpp", ""]],
        [],
        [["$ ", "muted"], ["ctest --test-dir build -R trail_picker", ""]],
        [["1/2 Test #12: trail_picker_focus ..........  ", ""], ["Passed", "success"], ["   0.41 sec", ""]],
        [["2/2 Test #13: trail_picker_filter .........  ", ""], ["Passed", "success"], ["   0.32 sec", ""]],
        [["100% tests passed", "success"], [", 0 tests failed out of 2", ""]],
        [["cinder-trail ", "info"], ["git:(", "accent"], ["develop", "danger"], [") $ ", "accent"]]
    ]

    // Settings › Providers, as SettingsProvidersPage reports them.
    // Settings → Providers when nothing needs the user. A provider with a setup state
    // (providerSetup) shows that state's badge, rows and guide instead.
    readonly property var providerStatus: [
        { id: "codex", name: "Codex CLI", note: "Codex CLI 0.162.1 is newer than the newest version FaifoCode has been tested with (0.154.0). It should work; some features may not.",
          badge: "Newer than tested", tone: "warning",
          rows: [["Version", "0.162.1"], ["Supported", "0.142.1 or newer · tested up to 0.154.0"],
                 ["Location", "~/.local/bin/codex"], ["Update with", "npm install -g @openai/codex@latest"]] },
        { id: "claude", name: "Claude Agent SDK", note: "", badge: "Ready", tone: "success",
          rows: [["Version", "Agent SDK 0.3.322 · Claude Code 2.1.322"], ["Signed in", "Claude subscription"],
                 ["Location", "/Applications/FaifoCode.app/Contents/Resources/claude-sidecar/index.mjs"]] },
        { id: "cursor", name: "Cursor CLI", note: "", badge: "Ready", tone: "success",
          rows: [["Version", "2026.9.18"], ["Supported", "2026.6.25 or newer · tested up to 2026.9.18"],
                 ["Location", "~/.local/bin/agent"]] }
    ]

    // What stops a provider and how the user fixes it. Each state follows what the daemon
    // reports: the version check (provider-compatibility.json: missing, outdated),
    // provider_unavailable, Claude's credential source ("none") and the provider's own text in
    // runtime.error (error, quoted as the provider wrote it). The commands are the daemon's
    // (CursorAdapter, the compatibility manifest) and the providers' documented ones. In the app,
    // Type in Terminal types a command for the user to run with Return; FaifoCode never runs it.
    // Codex and Cursor sign-ins stay with their CLIs; only the optional Anthropic API key is
    // saved by FaifoCode (Keychain, Settings → Providers). Here Type in Terminal only shows a toast.
    //   limits: rows for the Context & limits popover while this state lasts.
    //   blocking: the provider cannot start a turn, so the guide sits above the composer;
    //   otherwise a turn ended with it and the guide closes that turn in the transcript.
    //   source: who wrote `error` when it is not the provider (FaifoCode's own messages).
    //   summary: the reason as Settings → Providers says it, outside any turn.
    //   transient: about one model at one moment, so Settings does not flag the provider.
    //   topic: the failed conversation's title, when it is not "Speed up the cold start".
    //   A step with `turn` only applies in the conversation.
    readonly property var providerSetup: ({
        "cli-missing": {
            provider: "cursor", name: "Cursor", model: "Composer 2", blocking: true, tone: "danger",
            badge: "Not installed", title: "Cursor CLI isn't installed",
            reason: "FaifoCode runs Cursor through the Cursor CLI on this Mac and couldn't find it. The Cursor app alone is not enough.",
            error: "Cursor CLI was not found.", source: "FaifoCode",
            steps: [
                { text: "Install the Cursor CLI in a terminal.", command: "curl https://cursor.com/install -fsS | bash" },
                { text: "Sign in with the account that has your Cursor plan. A browser window opens.", command: "agent login" },
                { text: "Check again. Your message stays in the composer." }
            ],
            primary: "Check again", secondary: "Use Codex instead", secondaryAction: "switch:codex",
            still: "Still not found. Run agent --version in a terminal: if it fails there too, the install didn't finish. If it works there, quit and reopen FaifoCode so it sees the new location.",
            ready: "Cursor CLI 2026.9.18 is ready",
            rows: [["Supported", "2026.6.25 or newer · tested up to 2026.9.18"], ["Looked for", "agent and cursor-agent on PATH"]]
        },
        "cli-outdated": {
            provider: "codex", name: "Codex", model: "GPT-5.6 Luna", blocking: true, tone: "danger",
            badge: "Update needed", title: "Codex CLI 0.139.0 is too old",
            reason: "FaifoCode needs Codex CLI 0.142.1 or newer to talk to it. Updating keeps your Codex sign-in and settings.",
            steps: [
                { text: "Update the Codex CLI in a terminal.", command: "npm install -g @openai/codex@latest" },
                { text: "Installed it with Homebrew? Use this instead.", command: "brew upgrade codex" },
                { text: "Check again." }
            ],
            primary: "Check again", secondary: "Use Claude instead", secondaryAction: "switch:claude",
            ready: "Codex CLI 0.154.0 is ready",
            rows: [["Version", "0.139.0"], ["Supported", "0.142.1 or newer · tested up to 0.154.0"], ["Location", "~/.local/bin/codex"]]
        },
        "signed-out": {
            provider: "codex", name: "Codex", model: "GPT-5.6 Luna", blocking: true, tone: "danger",
            badge: "Not signed in", title: "Codex CLI isn't signed in",
            reason: "Codex is installed but has no account on this Mac. FaifoCode uses the CLI's own sign-in and does not store Codex credentials.",
            steps: [
                { text: "Sign in in a terminal. A browser window opens for your ChatGPT account.", command: "codex login" },
                { text: "Using an OpenAI API key instead? Pass it on standard input.", command: "printenv OPENAI_API_KEY | codex login --with-api-key" },
                { text: "Check again." }
            ],
            primary: "Check again", secondary: "Use Claude instead", secondaryAction: "switch:claude",
            ready: "Codex is signed in",
            rows: [["Version", "0.154.0"], ["Signed in", "No"], ["Location", "~/.local/bin/codex"]]
        },
        "claude-signed-out": {
            provider: "claude", name: "Claude", model: "Opus 5.5", blocking: true, tone: "danger",
            badge: "Not signed in", title: "Claude needs a sign-in",
            reason: "Claude runs from the Agent SDK bundled with FaifoCode. It can use your Claude subscription, signed in through Claude Code, or your own Anthropic API key.",
            steps: [
                { text: "Subscription: install Claude Code if you don't have it.", command: "curl -fsSL https://claude.ai/install.sh | bash" },
                { text: "Start it, type /login and finish in the browser.", command: "claude" },
                { text: "API key instead: add it in Settings › Providers › Claude API access." }
            ],
            primary: "Check again", secondary: "Add an API key", secondaryAction: "settings/providers",
            ready: "Claude is signed in",
            rows: [["Version", "Agent SDK 0.3.322 · Claude Code 2.1.322"], ["Signed in", "No credential found"]]
        },
        "sidecar-missing": {
            provider: "claude", name: "Claude", model: "Opus 5.5", blocking: true, tone: "danger",
            badge: "Damaged install", title: "FaifoCode can't find its Claude runtime",
            reason: "The Claude Agent SDK that ships inside FaifoCode is missing, often after an interrupted update. Your conversations are safe.",
            error: "Claude Agent SDK sidecar was not found.", source: "FaifoCode",
            steps: [
                { text: "Install the latest FaifoCode over this copy from Settings › Updates, or download it again." },
                { text: "Reopen FaifoCode. Nothing else needs to change." }
            ],
            primary: "Check for updates", primaryAction: "settings/updates",
            secondary: "Use Codex instead", secondaryAction: "switch:codex",
            ready: "Claude is ready",
            rows: [["Version", "Not found"], ["Expected at", "/Applications/FaifoCode.app/Contents/Resources/claude-sidecar/index.mjs"]]
        },
        "expired": {
            provider: "claude", name: "Claude", model: "Opus 5.5", blocking: false, tone: "danger",
            badge: "Sign-in expired", title: "Your Claude sign-in expired",
            reason: "Claude stopped this turn because its sign-in could not be renewed. Your message and the work so far are kept.",
            summary: "Claude's sign-in expired and could not be renewed. New turns fail until you sign in again.",
            error: "Failed to authenticate: OAuth session expired and could not be refreshed",
            steps: [
                { text: "Sign in again: start Claude Code in a terminal, type /login and finish in the browser.", command: "claude" },
                { text: "Retry. FaifoCode sends your last message again.", turn: true }
            ],
            primary: "Retry", secondary: "Use an API key", secondaryAction: "settings/providers",
            prompt: "Find what makes the first window take four seconds on a cold start.",
            rows: [["Version", "Agent SDK 0.3.322 · Claude Code 2.1.322"], ["Signed in", "Expired at 09:12"]]
        },
        "key-rejected": {
            provider: "claude", name: "Claude", model: "Opus 5.5", blocking: false, tone: "danger",
            badge: "Key rejected", title: "Anthropic rejected your API key",
            reason: "FaifoCode is set to use your Anthropic API key, and Anthropic refused it. The key may have been revoked, or its organization disabled.",
            summary: "Anthropic refuses the saved API key, so Claude turns fail. The key may have been revoked, or its organization disabled.",
            error: "Anthropic rejected this API key.", source: "FaifoCode",
            steps: [
                { text: "Create a new key in Anthropic Console › API keys." },
                { text: "Paste it in Settings › Providers › Claude API access and save." },
                { text: "Retry, or set Authentication back to your Claude subscription.", turn: true }
            ],
            primary: "Open Settings", primaryAction: "settings/providers", secondary: "Retry", secondaryAction: "retry",
            prompt: "Find what makes the first window take four seconds on a cold start.",
            rows: [["Version", "Agent SDK 0.3.322 · Claude Code 2.1.322"], ["Signed in", "API key · rejected"]]
        },
        "limit": {
            provider: "codex", name: "Codex", model: "GPT-5.6 Luna", blocking: false, tone: "warning",
            badge: "Limit reached", title: "You've used your Codex limit",
            reason: "Codex stopped here until your weekly limit resets on Nov 13 at 07:00. Nothing is lost; continue this conversation after the reset.",
            summary: "This week's Codex limit is used up. Codex turns fail until it resets on Nov 13 at 07:00.",
            error: "You've hit your weekly limit · resets Nov 13 at 7am",
            steps: [
                { text: "Wait for the reset. Limits in the composer shows the time left." },
                { text: "Or carry on in a new conversation with Claude or Cursor.", turn: true }
            ],
            primary: "View limits", primaryAction: "limits", secondary: "New conversation with Claude", secondaryAction: "new:claude",
            limits: [{ label: "Session · 5 hours", resets: "Resets Fri, 06 Nov  9:40 PM", used: 12 },
                     { label: "Weekly · all models", resets: "Resets Fri, 13 Nov  7:00 AM", used: 100 }],
            prompt: "Add a size limit and a warning to the journal, with a setting for it.", topic: "Journal size limit",
            rows: [["Version", "0.154.0"], ["Weekly limit", "100% used · resets Nov 13, 07:00"]]
        },
        "capacity": {
            provider: "codex", name: "Codex", model: "GPT-5.6 Luna", blocking: false, tone: "warning",
            badge: "Model busy", title: "GPT-5.6 Luna is at capacity",
            reason: "OpenAI couldn't run this model right now. Your account and limits are fine.", transient: true,
            error: "Selected model is at capacity. Please try a different model.",
            steps: [
                { text: "Choose another model for this conversation, then retry." },
                { text: "Or retry later with the same model." }
            ],
            primary: "Choose model", primaryAction: "model", secondary: "Retry", secondaryAction: "retry",
            prompt: "Add a size limit and a warning to the journal, with a setting for it.", topic: "Journal size limit",
            rows: [["Version", "0.154.0"], ["Last error", "Model at capacity · 10:42"]]
        },
        "plan-blocked": {
            provider: "cursor", name: "Cursor", model: "Composer 2", blocking: false, tone: "warning",
            badge: "Not on plan", title: "The Cursor CLI account can't use Composer 2",
            reason: "The Cursor app and the Cursor CLI sign in separately. The CLI is signed in to an account whose plan doesn't include this model.",
            summary: "The Cursor CLI is signed in to an account whose plan doesn't include Composer 2. The Cursor app signs in separately.",
            error: "Cursor blocked this model for the Cursor Agent CLI account (dev@example.com).",
            steps: [
                { text: "Sign the CLI in to the account that has this model.", command: "agent login" },
                { text: "Or choose Auto, or another model on the CLI's plan, and retry.", turn: true }
            ],
            primary: "Choose model", primaryAction: "model", secondary: "Retry", secondaryAction: "retry",
            prompt: "Trace how a staging tenant is created, end to end.", topic: "Trace an offline sync failure",
            rows: [["Version", "2026.9.18"], ["Signed in", "dev@example.com · plan without Composer 2"]]
        }
    })

    // Settings → Storage. Proportions follow a six-week journal measured on a working Mac
    // (most of the file was free pages SQLite never returned); the conversations are made up.
    readonly property var journalStorage: ({
        totalGb: 9.0, limitGb: 5, warnPercent: 80, oldest: "24 Sep 2026", lastCompaction: "Never",
        parts: [
            { label: "Conversation history", detail: "Messages, tool calls and command output", gb: 2.3 },
            { label: "Generated images", detail: "422 images at full size", gb: 1.2 },
            { label: "Activity and usage index", detail: "Activity groups, usage samples", gb: 0.3 },
            { label: "Free space", detail: "Left by deleted data; compacting returns it to macOS", gb: 5.2 }
        ],
        largest: [
            { number: "5498", title: "Port the image pipeline", provider: "Codex", size: "349 MB", note: "318 generated images" },
            { number: "5208", title: "Browser screenshot audit", provider: "Codex", size: "123 MB", note: "2,140 browser tool results" },
            { number: "7045", title: "Refactor the daemon journal", provider: "Codex", size: "115 MB", note: "6,800 commands" },
            { number: "8854", title: "Profile cold start", provider: "Claude", size: "80 MB", note: "5,200 commands" }
        ]
    })

    // Teams (concept): conversations that share one goal. The leader, who also writes the
    // requirements, assigns tasks; each developer owns a lane of the code (path prefixes) and a
    // reviewer checks the lanes it is given. A task has one owner, who also holds its worktree,
    // and acceptance criteria only the leader changes. Questions for the user wait in
    // `decisions`; `updates` are task changes that woke nobody and reach the leader as one digest.
    // Members are conversations of `repositories` above, so their rows open them.
    // `teams/live`: a team as its members write it. Choices are sentences, a task carries a long
    // Markdown description and lanes are long, and an update is a paragraph. The page and
    // its dialogs must stay inside their width with this content.
    // Synthetic long-form variant; no private repository tasks or source paths.
    readonly property var liveTeam: Object.assign({}, teams[0], {
        id: "pilot", name: "Sample release",
        goal: "Prepare a sample release with clear tasks, review criteria and decisions. "
              + "This fixture demonstrates layout only and contains no live project data."
    })

    // T-37 (ADR 0114 §10): the free space, in GB, under which the team page warns, and under
    // which it says builds should stop.
    readonly property int diskWarnGb: 20
    readonly property int diskStopGb: 12
    readonly property string unmovedConversationNote: "“Quick search” (Wait for startup or shutdown to finish, or answer the pending request before switching.) could not be moved to the main checkout and still points at the removed folder. Open it on another folder before its next turn."
    readonly property string dirtyWorktreeRefusal: "The worktree has uncommitted or untracked changes (2 files). Commit or discard them, then remove it again."
    readonly property string releaseBriefName: "Morning release brief"
    readonly property string releaseBriefPrompt: "Summarize the Cinder Trail release checks and surface any blockers before the 09:00 handoff."
    readonly property var releaseLead: repositories[0].conversations[0]

    function releaseMember(number, assignment) {
        const conversation = repositories[0].conversations.find(entry => entry.number === number)
        return Object.assign({
            number: conversation.number,
            title: conversation.title,
            provider: conversation.provider + " · " + conversation.model,
            lane: ""
        }, assignment)
    }

    readonly property var teams: [
        {
            id: "release", name: "Cinder Trail 1.4",
            goal: "Ship offline field notes. Keep the trail picker fast, prove notes survive a restart, and sign off the Linux release check.\n\n"
                  + "Context: the offline library now keeps the last selected trail and restores saved notes. "
                  + "Ask @agent/8213 about the bundled dataset and Linux smoke plan.\n\n"
                  + "Done means the keyboard review has passed, a note survives an offline restart, "
                  + "and the guide explains what happens to queued uploads.",
            repository: repositories[0].name, branch: releaseLead.worktree, paused: false, merges: "leader",
            turnBudget: 60, automaticTurns: 23,
            storage: { free: 64.2, worktrees: [
                { id: "T-2", path: "/workspace/cinder-trail-offline-notes", size: "4.2 GB" }] },
            members: [
                releaseMember("4821", { role: "leader", state: "working", now: "Tracking release checks" }),
                releaseMember("2035", { role: "developer", lane: "Trail picker",
                    state: "idle", now: "T-1 · review passed" }),
                releaseMember("8213", { role: "developer", lane: "Offline QA",
                    state: "blocked", now: "T-5 · waiting for D-1" }),
                releaseMember("8215", { role: "developer", lane: "Offline settings",
                    state: "working", now: "T-6 · preparing review" }),
                releaseMember("4583", { role: "reviewer", reviews: ["Trail picker", "Offline QA", "Offline settings"],
                    state: "idle", now: "T-1 · keyboard review passed" })
            ],
            tasks: [
                { id: "T-1", title: "Keep keyboard focus after filtering", owner: "2035", lane: "Trail picker",
                  state: "done", pr: "#412", branch: "fix/trail-picker", worktree: "", dependsOn: "",
                  criteria: [
                      { text: "Enter moves focus from the filter to the results", done: true },
                      { text: "Opening the selected trail works with the keyboard", done: true }],
                  history: [
                      { when: "Today, 10:12", text: "@agent/2035 submitted #412 for review" },
                      { when: "Today, 10:42", text: "@agent/4583 passed review: both keyboard checks passed" }] },
                { id: "T-2", title: "Restore a saved note after restart", owner: "8213", lane: "Offline QA",
                  state: "done", pr: "#405", branch: "fix/restore-note", worktree: "cinder-trail-offline-notes", dependsOn: "",
                  criteria: [
                      { text: "Restarting offline restores the note text and its trail", done: true },
                      { text: "Restoring a note does not queue a duplicate upload", done: true }],
                  history: [{ when: "Yesterday, 16:20", text: "@agent/4583 verified restore and sync; #405 merged" }] },
                { id: "T-3", title: "Verify trail picker with a large library", owner: "8213", lane: "Offline QA",
                  state: "doing", pr: "", branch: "test/large-trail-library", worktree: "cinder-trail-library", dependsOn: "",
                  criteria: [
                      { text: "Recently opened trails appear first", done: true },
                      { text: "Filtering preserves keyboard focus", done: true },
                      { text: "The picker handles 0, 1 and 200 saved trails", done: false }],
                  criteriaNote: "The leader added the 200-trail case this morning.",
                  history: [{ when: "Today, 11:30", text: "@agent/8213 asked @agent/2035 for the picker change it needs" }] },
                { id: "T-4", title: "Check the empty offline library", owner: "8213", lane: "Offline QA",
                  state: "todo", pr: "", branch: "", worktree: "", dependsOn: "T-3",
                  criteria: [{ text: "An empty library offers a way to save a trail", done: false }],
                  history: [{ when: "Today, 09:14", text: "@agent/4821 wrote the acceptance criteria" }] },
                { id: "T-5", title: "Verify an offline note on Linux", owner: "8213", lane: "Offline QA",
                  state: "blocked", pr: "#421", branch: "test/queued-uploads", worktree: "", dependsOn: "", decision: "D-1",
                  criteria: [
                      { text: "A note saves with the network off", done: false },
                      { text: "The note survives a restart", done: false }],
                  history: [{ when: "Today, 11:05", text: "The smoke test is waiting for the dataset choice" }] },
                { id: "T-6", title: "Show pending sync in settings", owner: "8215", lane: "Offline settings",
                  state: "review", pr: "#418", branch: "feat/pending-sync", worktree: "", dependsOn: "",
                  criteria: [
                      { text: "Settings show how many notes are waiting to sync", done: true },
                      { text: "The count clears once the queued notes upload", done: true }],
                  history: [{ when: "Today, 10:50", text: "@agent/8215 submitted #418 for review" }] },
                { id: "T-7", title: "Verify keyboard navigation in the field editor", owner: "", lane: "Trail picker",
                  state: "todo", pr: "", branch: "", worktree: "", dependsOn: "T-1",
                  criteria: [{ text: "Tab reaches the observation field and Save offline", done: false }],
                  history: [{ when: "Today, 09:20", text: "@agent/4821 wrote the acceptance criteria" }] },
                { id: "T-8", title: "Publish the offline release notes", owner: "4821", lane: "",
                  state: "todo", pr: "", branch: "", worktree: "", dependsOn: "T-1, T-3, T-5", decision: "D-2",
                  criteria: [
                      { text: "The Linux release gate passes", done: false },
                      { text: "The guide explains where queued notes appear", done: false }],
                  history: [{ when: "Today, 09:22", text: "@agent/4821 added the release gate as a dependency" }] }
            ],
            decisions: [
                { id: "D-1", question: datasetQuestion, detail: "The bundled set covers the release gate. The full QA set adds sync history.",
                  askedBy: releaseLead.number, task: "T-5", when: "8 min ago",
                  options: ["Bundled trail dataset", "Full QA dataset"], recommended: 0 },
                { id: "D-2", question: "Which languages should the offline guide ship in?",
                  detail: "The Vietnamese guide needs one more editorial review.",
                  askedBy: releaseLead.number, task: "T-8", when: "2 hours ago",
                  options: ["English only", "English and Vietnamese"], recommended: 0 }
            ],
            updates: [
                { icon: "check", text: "T-1 review passed · 2/2 criteria",
                  detail: "@agent/4583 · Keyboard focus and trail selection verified", when: "24 min ago" },
                { icon: "warning", text: "T-3 edited a file in the Trail picker lane", detail: "@agent/8213 · TrailList.qml", when: "30 min ago", warning: true },
                { icon: "clock", text: "T-5 is blocked on a decision", detail: "@agent/8213 · D-1 waits for you", when: "55 min ago" },
                { icon: "pull-request", text: "T-6 moved to In review", detail: "@agent/8215 · #418", when: "1 hour ago" }
            ]
        },
        {
            id: "docs", name: "Docs refresh",
            goal: "Bring the user guide in line with 1.4.",
            repository: "cinder-trail", branch: "docs/1.4", paused: false, merges: "user",
            turnBudget: 40, automaticTurns: 4,
            members: [
                { number: "5904", title: "Draft release notes", role: "leader", provider: "Claude · Opus 5.5",
                  lane: "", state: "idle", now: "Waiting for its first task list" },
                { number: "5911", title: "Rewrite the build guide", role: "developer", provider: "Claude · Opus 5.5",
                  lane: "Guides", state: "idle", now: "No task yet" },
                { number: "5923", title: "Review the user guide", role: "reviewer", provider: "Claude · Opus 5.5",
                  lane: "", reviews: ["Guides"], state: "idle", now: "No review yet" }
            ],
            tasks: [], decisions: [], updates: []
        }
    ]
}
