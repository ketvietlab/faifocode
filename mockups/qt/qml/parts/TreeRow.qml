// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo

// A compact tree row for the explorer and the Git changes, as VS Code lays its trees out:
// a 22 px row, a chevron on folders and no file icons, a 12 px step per level, and an indent
// guide under each ancestor's chevron. A file leaves the chevron's width free, so its name
// lines up with its sibling folders' names. Git status colours the name: a changed file
// also shows its letter, a folder holding changes shows a dot. Colours come from the kit's
// file row recipe and the guide's width from the tree guide recipe; the metrics and the
// guide's colour are this proposal's.
Basic.AbstractButton {
    id: row

    property int depth: 0
    property bool folder: false
    // A folder reads as open while checked.
    property string status: ""      // M, A, U, D, R; empty when unchanged
    property bool changesInside: false
    property string changeTone: ""  // a folder's strongest change: the colour of its dot
    property bool muted: false      // ignored or generated files
    property bool active: false

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    readonly property var recipe: FaifoTheme.fileRowRecipe(FaifoTheme.dark, FaifoTheme.zoom, active,
                                                           hovered, down, enabled, visualFocus)
    readonly property var guide: FaifoTheme.sidebarTreeGuideRecipe(FaifoTheme.dark, FaifoTheme.zoom)
    readonly property real inset: px(8)
    readonly property real step: px(12)
    readonly property real chevronBox: px(16)
    readonly property real gap: px(4)
    readonly property real chevronX: inset + depth * step
    readonly property real textX: chevronX + chevronBox + gap

    function toneColor(letter) {
        switch (letter) {
        case "A": case "U": return FaifoTheme.t.success
        case "D": return FaifoTheme.t.danger
        case "M": case "R": return FaifoTheme.t.warning
        default: return ""
        }
    }
    readonly property color nameColor: {
        if (active)
            return recipe.text
        const tone = toneColor(folder ? changeTone : status)
        if (tone !== "")
            return tone
        return muted ? FaifoTheme.t.textMuted : FaifoTheme.t.textSecondary
    }

    checkable: folder
    hoverEnabled: true
    padding: 0
    implicitHeight: px(22)
    implicitWidth: textX + nameText.implicitWidth + px(28)
    Accessible.role: folder ? Accessible.TreeItem : Accessible.ListItem
    Accessible.name: text
    Accessible.description: status

    background: Rectangle {
        color: row.recipe.background
        border.width: row.recipe.focusRing.a > 0 ? 1 : 0
        border.color: row.recipe.focusRing
    }

    contentItem: Item {
        // One guide per ancestor, under its chevron; neighbouring rows join them into lines.
        Repeater {
            model: row.depth
            Rectangle {
                required property int index
                objectName: "treeIndentGuide"
                x: row.inset + index * row.step + row.chevronBox / 2 - row.leftPadding
                width: Math.max(1, row.guide.width)
                height: row.height
                y: -row.topPadding
                // The kit's sidebar border is too close to the pane to read as a guide.
                color: FaifoTheme.t.textMuted
                opacity: 0.35
            }
        }

        FaifoIcon {
            visible: row.folder
            x: row.chevronX - row.leftPadding
            anchors.verticalCenter: parent.verticalCenter
            width: row.chevronBox
            name: row.checked ? "chevron-down" : "chevron-right"
            box: row.px(12)
            color: FaifoTheme.t.textMuted
        }

        Text {
            id: nameText
            x: row.textX - row.leftPadding
            width: parent.width - x - marker.width - row.px(8)
            anchors.verticalCenter: parent.verticalCenter
            text: row.text
            elide: Text.ElideMiddle
            color: row.nameColor
            font.family: FaifoTheme.fontFamily
            font.pixelSize: row.px(13)
        }

        Item {
            id: marker
            anchors.right: parent.right
            anchors.rightMargin: row.px(10)
            anchors.verticalCenter: parent.verticalCenter
            width: row.folder ? row.px(6) : letter.implicitWidth
            height: parent.height
            Rectangle {
                visible: row.folder && row.changesInside
                anchors.centerIn: parent
                width: row.px(6)
                height: width
                radius: width / 2
                color: row.toneColor(row.changeTone) || FaifoTheme.t.textMuted
                opacity: 0.8
            }
            Text {
                id: letter
                visible: !row.folder && row.status !== ""
                anchors.verticalCenter: parent.verticalCenter
                text: row.status
                color: row.active ? row.recipe.text : row.nameColor
                font.family: FaifoTheme.fontFamily
                font.pixelSize: row.px(11)
                font.weight: Font.Medium
            }
        }
    }
}
