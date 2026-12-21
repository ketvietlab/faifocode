// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo

// The turns of a conversation as points to go back to: choose one, see what happens to each
// file, then confirm. The user's own changes stay.
ColumnLayout {
    id: pane
    required property var window
    required property string number
    readonly property var rewind: window.flows.rewind
    readonly property bool available: rewind.available(number) && !rewind.gone
    readonly property int chosen: rewind.chosen
    readonly property var effects: chosen ? rewind.effects(chosen) : []
    readonly property var changed: effects.filter(f => f.action !== "keep")
    readonly property var kept: effects.filter(f => f.action === "keep")
    readonly property string blocker: chosen ? rewind.blocker(chosen) : ""
    readonly property var result: rewind.result
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    function files(n) { return n + (n === 1 ? " file" : " files") }
    objectName: "rewindPane"
    spacing: 0

    Basic.ScrollView {
        id: scroll
        Layout.fillWidth: true
        Layout.fillHeight: true
        contentWidth: availableWidth
        // Without this an invisible bar takes the clicks on the last row.
        Basic.ScrollBar.horizontal.policy: Basic.ScrollBar.AlwaysOff
        clip: true
        Column {
            x: pane.px(16)
            width: scroll.availableWidth - 2 * x
            topPadding: pane.px(16)
            bottomPadding: pane.px(16)
            spacing: pane.px(14)

            FaifoEmptyState {
                visible: !pane.available
                width: parent.width
                iconName: "restore"
                objectName: "rewindEmpty"
                title: pane.rewind.available(pane.number) ? "The worktree was cleaned up" : "No points to go back to"
                message: pane.rewind.available(pane.number) ? "Its files are gone from this machine, and the saved points with them. The branch stays."
                         : "FaifoCode saves the files before each turn of an Agent that has a worktree to itself."
            }
            FlowText {
                visible: pane.available
                width: parent.width
                text: "Go back to the files as they were before a turn. The conversation and its messages stay, and so do your own changes."
            }
            FaifoBanner {
                objectName: "rewindBusy"
                visible: pane.available && pane.rewind.busy
                width: parent.width
                title: "@agent/" + pane.number + " is working"
                message: "Its files can still change. Look around now, and go back once the turn ends."
                actionText: "Stop the turn"
                onActionTriggered: pane.rewind.stopTurn()
            }
            FaifoBanner {
                objectName: "rewindResult"
                visible: pane.available && !!pane.result
                width: parent.width
                tone: pane.result && pane.result.status === "failed" ? FaifoTheme.BannerTone.Danger : FaifoTheme.BannerTone.Info
                title: !pane.result ? "" : pane.result.status === "failed" ? "Nothing was changed"
                     : pane.result.status === "undone" ? "The rewind is undone" : "The files are as they were before turn " + pane.result.turn
                message: !pane.result ? "" : pane.result.status === "done"
                         ? pane.result.files.map(f => f.text + " " + f.path).join("\n") : pane.result.text
                actionText: !pane.result ? "" : pane.result.status === "done" ? "Undo" : pane.result.status === "failed" ? "Try again" : ""
                onActionTriggered: pane.result.status === "done" ? pane.rewind.undo() : pane.rewind.rewind()
            }

            Column {
                visible: pane.available
                width: parent.width
                Repeater {
                    model: pane.available ? pane.rewind.turns : []
                    FaifoChoice {
                        required property var modelData
                        readonly property int fileCount: modelData.changes.length
                        objectName: "rewindTurn" + modelData.n
                        width: parent.width
                        kind: FaifoTheme.ToggleKind.Radio
                        checkable: true
                        enabled: !modelData.expired
                        checked: pane.chosen === modelData.n
                        text: "Before turn " + modelData.n + " · " + modelData.when
                        description: modelData.title + " · " + (modelData.expired ? "Removed after 7 days"
                                     : fileCount ? pane.files(fileCount) : "No files changed")
                        onClicked: { pane.rewind.choose(modelData.n); checked = Qt.binding(() => pane.chosen === modelData.n) }
                    }
                }
            }

            Column {
                visible: pane.available && pane.chosen > 0 && (!pane.result || pane.result.status === "failed")
                width: parent.width
                spacing: pane.px(8)
                FlowText {
                    objectName: "rewindSummary"
                    width: parent.width
                    font.weight: Font.DemiBold
                    color: FaifoTheme.t.textMain
                    text: pane.changed.length ? pane.files(pane.changed.length) + " would change" + (pane.kept.length ? " · " + pane.kept.length + " of yours stay" : "")
                                              : "No files would change"
                }
                Repeater {
                    model: pane.effects
                    Column {
                        id: file
                        required property var modelData
                        readonly property bool opened: pane.rewind.openPath === modelData.path
                        readonly property bool keeps: modelData.action === "keep"
                        width: parent.width
                        spacing: pane.px(4)
                        Basic.AbstractButton {
                            id: head
                            objectName: "rewindFile-" + file.modelData.path
                            width: parent.width
                            implicitHeight: names.implicitHeight + pane.px(12)
                            enabled: file.modelData.diffs.length > 0
                            hoverEnabled: true
                            Accessible.name: file.modelData.path + ", " + action.text
                            onClicked: pane.rewind.openPath = file.opened ? "" : file.modelData.path
                            background: Rectangle {
                                radius: pane.px(6)
                                color: head.hovered ? FaifoTheme.t.surfaceHover : "transparent"
                                border.width: head.visualFocus ? 2 : 0
                                border.color: FaifoTheme.t.focusBorder
                            }
                            contentItem: Item {
                                FaifoIcon { x: pane.px(4); y: pane.px(8); box: pane.px(12); visible: head.enabled; name: file.opened ? "chevron-down" : "chevron-right"; color: FaifoTheme.t.textMuted }
                                Column {
                                    id: names
                                    x: pane.px(24)
                                    y: pane.px(6)
                                    width: action.x - x - pane.px(8)
                                    FlowText { width: parent.width; wrapMode: Text.WrapAnywhere; color: FaifoTheme.t.textMain; text: file.modelData.path }
                                    FlowText { visible: text !== ""; width: parent.width; size: 12; text: file.modelData.note }
                                }
                                FaifoBadge {
                                    id: action
                                    anchors.right: parent.right
                                    anchors.rightMargin: pane.px(4)
                                    y: pane.px(4)
                                    text: ({ restore: "Restore", "delete": "Remove", recreate: "Bring back", keep: "Stays yours" })[file.modelData.action]
                                    tone: file.keeps ? FaifoTheme.BadgeTone.Accent : file.modelData.action === "delete" ? FaifoTheme.BadgeTone.Danger : FaifoTheme.BadgeTone.Warning
                                }
                            }
                        }
                        Repeater {
                            model: file.opened ? file.modelData.diffs : []
                            Column {
                                id: part
                                required property var modelData
                                width: file.width
                                FlowText { x: pane.px(24); size: 12; text: (file.keeps ? "Turn " + part.modelData.turn + " changed this. It stays." : "Turn " + part.modelData.turn + " · this is taken back") }
                                Item {
                                    width: parent.width
                                    implicitHeight: diff.implicitHeight
                                    clip: true
                                    FaifoDiffView { id: diff; width: parent.width; lines: parseUnified(part.modelData.diff) }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    Rectangle {
        Layout.fillWidth: true
        visible: pane.available && pane.chosen > 0 && (!pane.result || pane.result.status === "failed")
        implicitHeight: bar.implicitHeight + pane.px(20)
        color: FaifoTheme.t.panelBgSubtle
        Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
        Flow {
            id: bar
            x: pane.px(16)
            y: pane.px(10)
            width: parent.width - 2 * x
            spacing: pane.px(8)
            FlowText { visible: pane.blocker !== ""; width: parent.width; color: FaifoTheme.t.warning; text: pane.blocker }
            FaifoButton {
                objectName: "rewindOpen"
                text: "Go back to before turn " + pane.chosen
                variant: FaifoTheme.ButtonVariant.Primary
                enabled: pane.blocker === ""
                onClicked: confirm.open()
            }
            FixtureMenu { events: [{ text: "Next rewind fails", run: () => pane.rewind.failNext = true }] }
        }
    }

    FaifoDialog {
        id: confirm
        objectName: "rewindConfirm"
        title: "Go back to before turn " + pane.chosen + "?"
        FlowText {
            Layout.fillWidth: true
            size: 14
            text: pane.files(pane.changed.length) + " in " + pane.rewind.worktree + " change back: "
                  + pane.changed.map(f => f.path.split("/").pop()).join(", ") + "."
                  + (pane.kept.length ? "\n\nYour own changes stay: " + pane.kept.map(f => f.path.split("/").pop()).join(", ") + "." : "")
                  + "\n\nNo commit or push is undone. You can undo this until the next turn starts."
        }
        actions: [
            FaifoButton { text: "Cancel"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: confirm.reject() },
            FaifoButton { objectName: "rewindConfirmGo"; text: "Go back"; variant: FaifoTheme.ButtonVariant.Danger; onClicked: { confirm.accept(); pane.rewind.rewind() } }
        ]
    }
}
