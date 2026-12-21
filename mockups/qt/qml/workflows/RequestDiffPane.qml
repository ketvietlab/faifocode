// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo
import "PullRequestData.js" as Requests

// What one pull request changes, at the commit the user reads. A newer commit is announced and
// waits: the diff and the notes stay as they are until the user opens it.
ColumnLayout {
    id: pane
    required property var window
    required property int number
    readonly property var flows: window.flows
    readonly property string key: Requests.keyOf(number)
    readonly property var set: flows.review.setOf(key)
    readonly property string newest: number ? flows.headOf(number) : ""
    readonly property bool behind: !!set && set.version !== newest
    readonly property var paths: set ? set.files.map(f => flows.review.pathOf(f)) : []
    // The file the user picked for each pull request.
    property var picked: ({})
    readonly property string path: paths.includes(picked[number]) ? picked[number] : paths[0] || ""
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    function pick(file) { picked = Object.assign({}, picked, { [number]: file }) }
    // The mock's reset clears the diffs while a tab still shows one.
    function restore() { if (number && !set) flows.openRequest(number, false) }
    // Opens at the file with the user's notes, else at the first one.
    function begin() {
        restore()
        const noted = flows.review.notesOf(key)[0]
        if (number && !picked[number]) pick(noted ? noted.path : paths[0])
    }
    onSetChanged: if (!set) Qt.callLater(restore)
    onNumberChanged: begin()
    Component.onCompleted: begin()
    objectName: "requestDiffPane"
    spacing: 0

    ColumnLayout {
        Layout.fillWidth: true
        Layout.margins: pane.px(12)
        spacing: pane.px(4)
        FlowText {
            objectName: "requestDiffReference"
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.weight: Font.DemiBold
            color: FaifoTheme.t.textMain
            text: pane.set ? pane.set.slug + " #" + pane.number + " · " + pane.set.version : ""
        }
        FlowText { Layout.fillWidth: true; size: 12; wrapMode: Text.Wrap; text: pane.set ? pane.set.title : "" }
        FaifoSelect {
            objectName: "requestDiffFile"
            Layout.fillWidth: true
            Layout.topMargin: pane.px(4)
            Accessible.name: "Changed file"
            model: pane.paths
            currentIndex: pane.paths.indexOf(pane.path)
            onActivated: index => pane.pick(pane.paths[index])
        }
    }
    FaifoBanner {
        objectName: "requestDiffNewer"
        Layout.fillWidth: true
        Layout.leftMargin: pane.px(12)
        Layout.rightMargin: pane.px(12)
        Layout.bottomMargin: pane.px(12)
        visible: pane.behind
        tone: FaifoTheme.BannerTone.Info
        title: "New commit " + pane.newest
        message: "You are reading " + (pane.set ? pane.set.version : "") + ". This diff and your notes stay until you open the new one."
        actionText: "Open " + pane.newest
        onActionTriggered: pane.flows.readNewest(pane.number)
    }
    DiffReviewPane {
        Layout.fillWidth: true
        Layout.fillHeight: true
        window: pane.window
        review: pane.flows.review
        worktree: pane.key
        path: pane.path
        heading: pane.set ? pane.set.branch + " into " + pane.set.base : ""
        staleTitle: "This commit changed lines you wrote about"
        newest: pane.newest
        canOpen: false
        changeEvents: [{ text: "New commit on #" + pane.number, enabled: !!pane.flows.pulls.pushOf(pane.number),
                         run: () => pane.flows.pulls.receive(pane.flows.pulls.pushOf(pane.number)) }]
        onFileRequested: path => pane.pick(path)
    }
}
