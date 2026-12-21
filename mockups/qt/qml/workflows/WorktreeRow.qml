// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// One worktree in the list: what it is, what it takes, and why it stays or can go.
Item {
    id: row
    required property var worktree
    required property string reason
    required property string cleanReason
    property bool selected: false
    property bool divider: false
    readonly property bool canGo: reason === ""
    readonly property bool narrow: width < px(620)
    signal toggled()
    signal agentRequested()
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    objectName: "worktreeRow-" + worktree.id
    implicitHeight: words.implicitHeight + px(22)

    Rectangle { visible: row.divider; width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
    FaifoCheckbox {
        id: check
        objectName: "worktreeCheck-" + row.worktree.id
        x: row.px(12)
        y: row.px(9)
        text: ""
        enabled: row.canGo
        checked: row.selected
        Accessible.name: "Select " + row.worktree.branch
        Accessible.description: row.canGo ? row.cleanReason : "Kept: " + row.reason
        // The model decides; keep showing what it holds.
        onClicked: { row.toggled(); checked = Qt.binding(() => row.selected) }
    }
    Column {
        id: words
        x: row.px(44)
        y: row.px(11)
        width: figures.x - x - row.px(16)
        spacing: row.px(3)
        FlowText { width: parent.width; size: 14; wrapMode: Text.WrapAnywhere; font.weight: Font.Medium; color: FaifoTheme.t.textMain; text: row.worktree.branch }
        FlowText { width: parent.width; size: 12; wrapMode: Text.WrapAnywhere; text: row.worktree.repo + " · " + row.worktree.machine + " · " + row.worktree.path }
        FlowText {
            objectName: "worktreeReason-" + row.worktree.id
            width: parent.width
            size: 12
            color: row.canGo ? FaifoTheme.t.success : FaifoTheme.t.textSecondary
            text: row.canGo ? "Can go: " + row.cleanReason : "Kept: " + row.reason
        }
        Row {
            visible: row.narrow
            spacing: row.px(8)
            FaifoBadge { visible: !!row.worktree.request; text: "#" + row.worktree.request + " " + row.worktree.requestState }
            FlowText { size: 12; wrapMode: Text.NoWrap; text: "Last used " + row.worktree.active.toLowerCase() }
        }
    }
    Row {
        id: figures
        anchors.right: parent.right
        anchors.rightMargin: row.px(14)
        y: row.px(11)
        spacing: row.px(12)
        Item {
            visible: !row.narrow
            width: row.px(110)
            height: badge.height
            FaifoBadge {
                id: badge
                visible: !!row.worktree.request
                text: "#" + row.worktree.request + " " + row.worktree.requestState
                tone: row.worktree.requestState === "Merged" ? FaifoTheme.BadgeTone.Accent : FaifoTheme.BadgeTone.Success
            }
        }
        FlowText { visible: !row.narrow; width: row.px(96); wrapMode: Text.NoWrap; text: row.worktree.active }
        FlowText { width: row.px(56); wrapMode: Text.NoWrap; horizontalAlignment: Text.AlignRight; color: FaifoTheme.t.textMain; text: row.worktree.gb.toFixed(1) + " GB" }
        FaifoIconButton {
            controlSize: FaifoTheme.ControlSize.Small
            enabled: row.worktree.agent !== ""
            iconName: "chat"
            text: row.worktree.agent ? "Open @agent/" + row.worktree.agent : "No conversation uses it"
            onClicked: row.agentRequested()
        }
    }
}
