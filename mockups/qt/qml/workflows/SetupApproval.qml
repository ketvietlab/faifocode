// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// The commands of a setup or a build, and the user's word that they read exactly these. A change
// while the dialog is open takes that back.
Column {
    id: approval
    required property var setup
    required property string repo
    required property string base
    property string label: ""
    property string path: ""
    property string seen: ""
    readonly property string key: setup.currentKey(repo, base, label)
    readonly property bool approved: setup.isApproved(repo, base, label)
    readonly property bool read: seen !== "" && seen === key
    readonly property bool ready: approved || read
    function approve() { return approved || (read && setup.approve(repo, base, label, seen)) }
    function reset() { seen = "" }
    spacing: FaifoTheme.px(14, FaifoTheme.zoom)

    SetupSummary { width: parent.width; setup: approval.setup; repo: approval.repo; base: approval.base; label: approval.label; path: approval.path }
    FaifoCheckbox {
        objectName: "setupRead"
        visible: !approval.approved
        width: parent.width
        wordWrap: true
        text: "I read these commands and want to run them there"
        checked: approval.read
        onToggled: { approval.seen = checked ? approval.key : ""; checked = Qt.binding(() => approval.read) }
    }
}
