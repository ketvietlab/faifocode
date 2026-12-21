// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo

// What a cleanup removes and what it leaves, then one result for each worktree.
FaifoDialog {
    id: dialog
    objectName: "worktreeCleanup"
    required property var resources
    readonly property var preview: resources.preview
    readonly property bool done: resources.results.length > 0
    readonly property var rows: done ? resources.results : preview ? preview.items : []
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    function count(n) { return n + (n === 1 ? " worktree" : " worktrees") }

    title: done ? "Cleanup result" : "Clean up " + count(rows.length)
    width: parent ? Math.min(px(600), parent.width - 2 * recipe.margin) : px(600)
    onClosed: resources.closePreview()

    Basic.ScrollView {
        id: body
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredHeight: content.implicitHeight
        contentWidth: availableWidth
        // Without this an invisible bar takes the clicks on the last row.
        Basic.ScrollBar.horizontal.policy: Basic.ScrollBar.AlwaysOff
        clip: true
        Column {
            id: content
            width: body.availableWidth
            spacing: dialog.px(12)
            FlowText {
                objectName: "cleanupSummary"
                width: parent.width
                text: {
                    if (!dialog.done)
                        return "This removes " + dialog.count(dialog.rows.length) + " and frees about " + (dialog.preview ? dialog.preview.gb.toFixed(1) : 0)
                               + " GB. Branches, pull requests and conversations stay. Each worktree is checked again first; one that changed is kept."
                    const of = status => dialog.resources.results.filter(r => r.status === status).length
                    return "Removed " + of("removed") + ", kept " + of("kept") + ", failed " + of("failed") + ". " + dialog.resources.freedGb.toFixed(1) + " GB freed."
                }
            }
            Repeater {
                model: dialog.rows
                Item {
                    id: row
                    required property var modelData
                    readonly property string status: modelData.status || ""
                    objectName: "cleanup-" + modelData.id
                    width: content.width
                    implicitHeight: words.implicitHeight + dialog.px(6)
                    FaifoIcon {
                        y: dialog.px(2)
                        box: dialog.px(15)
                        name: ({ removed: "check", kept: "shield", failed: "error" })[row.status] || "folder"
                        color: ({ removed: FaifoTheme.t.success, kept: FaifoTheme.t.warning, failed: FaifoTheme.t.danger })[row.status] || FaifoTheme.t.textSecondary
                    }
                    Column {
                        id: words
                        x: dialog.px(26)
                        width: (retry.visible ? retry.x : size.x) - x - dialog.px(10)
                        spacing: dialog.px(2)
                        FlowText { width: parent.width; wrapMode: Text.WrapAnywhere; color: FaifoTheme.t.textMain; text: row.modelData.branch }
                        FlowText {
                            width: parent.width
                            size: 12
                            wrapMode: Text.Wrap
                            text: row.status ? ({ removed: "", kept: "Kept. ", failed: "Failed. " })[row.status] + row.modelData.text
                                             : row.modelData.repo + " · " + row.modelData.path
                        }
                    }
                    FlowText { id: size; visible: !retry.visible; anchors.right: parent.right; wrapMode: Text.NoWrap; text: row.modelData.gb.toFixed(1) + " GB" }
                    FaifoButton {
                        id: retry
                        objectName: "cleanupRetry-" + row.modelData.id
                        visible: row.status === "failed"
                        anchors.right: parent.right
                        text: "Try again"
                        controlSize: FaifoTheme.ControlSize.Small
                        onClicked: dialog.resources.retry(row.modelData.id)
                    }
                }
            }
        }
    }
    actions: [
        FaifoButton { objectName: "cleanupClose"; text: dialog.done ? "Close" : "Cancel"; variant: dialog.done ? FaifoTheme.ButtonVariant.Primary : FaifoTheme.ButtonVariant.Ghost; onClicked: dialog.reject() },
        FaifoButton {
            objectName: "cleanupConfirm"
            visible: !dialog.done
            text: "Remove " + dialog.count(dialog.rows.length)
            variant: FaifoTheme.ButtonVariant.Danger
            onClicked: dialog.resources.clean()
        }
    ]
}
