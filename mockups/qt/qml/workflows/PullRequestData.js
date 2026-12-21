// SPDX-License-Identifier: MPL-2.0
.pragma library
.import "WorkflowData.js" as Data

// The two ends of each fixture pull request and what differs between them, by commit. It is what
// GitHub has, so it never holds a worktree's uncommitted files. #418 and #427 are both work of
// @agent/8215 and change the same file, which shows whether notes stay with their pull request.
var slug = "cinder-labs/cinder-trail"
var repo = "cinder-trail"
// The team's reviewer, who goes on whatever the user writes.
var reviewer = "4583"

var reasonDiff =
    "@@ -45,4 +45,6 @@ LastSyncRow\n" +
    "     Text {\n" +
    "         text: qsTr(\"Last sync: %1\").arg(queue.lastSync)\n" +
    "+        ToolTip.visible: hover.hovered && queue.waiting\n" +
    "+        ToolTip.text: queue.waitingReason\n" +
    "     }\n" +
    " }\n"
var reasonTextDiff =
    "@@ -12,3 +12,8 @@ class SyncQueue\n" +
    " public:\n" +
    "     int pendingCount() const;\n" +
    "+    // Why nothing uploads now, in words for the user.\n" +
    "+    QString waitingReason() const {\n" +
    "+        return online_ ? QString() : tr(\"No connection\");\n" +
    "+    }\n" +
    "+\n" +
    "     void flush();\n"
var uploadsDiff =
    "@@ -30,2 +30,8 @@ UploadTests\n" +
    " }\n" +
    "+void UploadTests::sendsQueueAfterReconnect() {\n" +
    "+    SyncQueue queue;\n" +
    "+    queue.add(note(\"Ember Ridge\"));\n" +
    "+    queue.setOnline(true);\n" +
    "+    QTRY_COMPARE(queue.pendingCount(), 0);\n" +
    "+}\n" +
    " \n"
var bannerDiff =
    "@@ -0,0 +1,5 @@\n" +
    "+import QtQuick\n" +
    "+Banner {\n" +
    "+    visible: !Network.online\n" +
    "+    text: qsTr(\"Offline. Your notes are saved here.\")\n" +
    "+}\n"
var cacheDiff =
    "@@ -58,3 +58,4 @@ void TileCache::evict()\n" +
    "     if (used_ < limit_)\n" +
    "         return;\n" +
    "+    pinned_ = trailsInUse();\n" +
    "     removeOldest();\n"
var cacheDiffLater =
    "@@ -58,3 +58,5 @@ void TileCache::evict()\n" +
    "     if (used_ < limit_)\n" +
    "         return;\n" +
    "+    pinned_ = trailsInUse();\n" +
    "+    pinned_.merge(trailsShown());\n" +
    "     removeOldest();\n"
var linksDiff =
    "@@ -21,3 +21,5 @@ def export(atlas):\n" +
    "     screens = atlas.screens\n" +
    "+    for link in atlas.links:\n" +
    "+        check(link, screens)\n" +
    "     write(screens)\n" +
    " \n"
var restoreDiff =
    "@@ -77,3 +77,4 @@ void NoteStore::open()\n" +
    "     readIndex();\n" +
    "+    restoreDraft(lastOpen_);\n" +
    "     emit ready();\n" +
    " }\n"

function file(path, added, removed, diff) {
    var parts = path.split("/")
    return { name: parts.pop(), path: parts.join("/"), added: added, removed: removed, diff: diff }
}
// `head` is only for a pull request that Attention does not follow any more.
var ends = {
    418: { base: "release/1.4", branch: Data.storyWorktree, commits: {
        // The worktree has a test that this commit does not.
        c41f7e2: Data.reviewFiles("first").slice(0, 2),
        e77a013: Data.reviewFiles("edited") } },
    427: { base: "release/1.4", branch: "feat/sync-reason", commits: {
        "3b8e5d1": [file("src/settings/SyncSettings.qml", 2, 0, reasonDiff), file("src/sync/SyncQueue.h", 5, 0, reasonTextDiff)] } },
    421: { base: "release/1.4", branch: "test/queued-uploads", commits: { "77be310": [file("tests/upload-tests.cpp", 6, 0, uploadsDiff)] } },
    424: { base: "release/1.4", branch: "feat/offline-banner", commits: { "0f3d6aa": [file("src/shared/OfflineBanner.qml", 5, 0, bannerDiff)] } },
    430: { base: "release/1.4", branch: "hotfix/1.4.1", commits: {
        a91c04d: [file("src/tiles/TileCache.cpp", 1, 0, cacheDiff)], d02b9a4: [file("src/tiles/TileCache.cpp", 2, 0, cacheDiffLater)] } },
    431: { base: "develop", branch: "fix/atlas-links", commits: { "5e2b7f0": [file("tools/export_atlas.py", 2, 0, linksDiff)] } },
    405: { base: "release/1.4", branch: "fix/restore-note", head: "b60d1f3", title: "Restore a saved note after restart",
           owner: { number: "2035", title: "Trail picker focus" }, commits: { b60d1f3: [file("src/notes/NoteStore.cpp", 1, 0, restoreDiff)] } }
}
var sampleNotes = [
    { path: "src/sync/SyncQueue.cpp", hunk: 0, first: 3, last: 6, text: "Keep the error branch. Without it a failed upload looks like a finished one." },
    { path: "src/sync/SyncQueue.cpp", hunk: 1, first: 2, last: 5, text: "Add a test for the count while an upload is running." }
]
// The space keeps it apart from every branch: Git allows "#" in a branch name, but no space.
function keyOf(number) { return slug + " #" + number }
function filesOf(number, commit) { return ends[number].commits[commit] || [] }
