// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// Exactly what a setup, or with a label a build on a Runner, would run: the machine, the folder and
// the commands, and where they come from. After a change it shows them beside the approved ones.
Column {
    id: summary
    required property var setup
    required property string repo
    required property string base
    property string label: ""
    property string path: ""
    readonly property var config: setup.setupFor(repo, base, label)
    readonly property bool approved: setup.isApproved(repo, base, label)
    readonly property bool before: !!setup.approvalOf(repo, label)
    readonly property var lines: setup.changes(repo, base, label)
    readonly property var others: setup.otherChanges(repo, base, label)
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    spacing: px(10)

    FaifoBanner {
        objectName: "setupChanged"
        width: parent.width
        visible: !summary.approved
        tone: FaifoTheme.BannerTone.Warning
        title: summary.before ? "Changed since you approved it" : "You have not approved these commands yet"
        message: (summary.others.length ? summary.others.join(". ") + ". " : "")
                 + (summary.label ? "The commands run on whichever Runner takes the build." : "The commands run with your account's access.") + " Read them before you approve."
    }
    Repeater {
        model: summary.config ? [["From", "The YAML file in .faifocode on " + summary.base],
                                 ["Machine", summary.config.machine],
                                 ["Folder", (summary.path ? summary.path + "/" : "") + (summary.config.folder === "." ? "" : summary.config.folder)]] : []
        Item {
            required property var modelData
            width: summary.width
            implicitHeight: value.implicitHeight
            FlowText { width: summary.px(80); text: modelData[0] }
            FlowText { id: value; x: summary.px(80); width: parent.width - x; wrapMode: Text.WrapAnywhere; color: FaifoTheme.t.textMain; text: modelData[1] || (summary.label ? "A copy of the snapshot" : "The worktree's folder") }
        }
    }
    Rectangle {
        width: parent.width
        height: commands.height + summary.px(16)
        radius: summary.px(6)
        color: FaifoTheme.t.panelBgSubtle
        border.color: FaifoTheme.t.panelBorder
        Column {
            id: commands
            x: summary.px(12)
            y: summary.px(8)
            width: parent.width - 2 * x
            spacing: summary.px(4)
            Repeater {
                model: summary.lines
                FlowText {
                    required property var modelData
                    width: commands.width
                    wrapMode: Text.WrapAnywhere
                    font.family: FaifoTheme.monoFontFamily
                    font.strikeout: modelData.kind === "remove"
                    color: summary.approved ? FaifoTheme.t.textMain : modelData.kind === "add" ? FaifoTheme.t.success
                         : modelData.kind === "remove" ? FaifoTheme.t.danger : FaifoTheme.t.textMain
                    text: (summary.approved ? "$ " : modelData.kind === "add" ? "+ " : modelData.kind === "remove" ? "− " : "$ ") + modelData.text
                    Accessible.name: (modelData.kind === "add" ? "New: " : modelData.kind === "remove" ? "Removed: " : "") + modelData.text
                }
            }
        }
    }
}
