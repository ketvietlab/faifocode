// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// The miniature app inside a map node. The Atlas owns the shared preview state.
Rectangle {
    id: preview

    required property var node
    required property int step
    required property bool current
    required property string trail
    required property string savedNote
    signal trailSelected(string name)
    signal advanced()
    signal saved(string note)
    signal activated()

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    implicitHeight: Math.max(px(344), nodeBody.y + nodeBody.implicitHeight + nodeFooter.height + px(12))
    radius: px(9)
    color: FaifoTheme.t.panelBg
    border.color: current ? FaifoTheme.t.accentBorder : FaifoTheme.t.panelBorder
    border.width: current ? 2 : 1

    component Caption: Text {
        color: FaifoTheme.t.textSecondary
        font.family: FaifoTheme.fontFamily
        font.pixelSize: preview.px(11)
        wrapMode: Text.WordWrap
    }

    component TrailChoice: FaifoTreeItem {
        width: parent.width
        iconName: checked ? "check" : "download"
        checked: text === preview.trail
        onClicked: preview.trailSelected(text)
    }

    Item {
        width: parent.width
        height: preview.px(42)
        Row {
            x: preview.px(12)
            anchors.verticalCenter: parent.verticalCenter
            spacing: preview.px(8)
            Text {
                text: String(preview.step + 1).padStart(2, "0")
                color: FaifoTheme.t.textMuted
                font.family: FaifoTheme.monoFontFamily
                font.pixelSize: preview.px(12)
            }
            Text {
                text: preview.node.title
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: preview.px(13)
                font.weight: Font.DemiBold
            }
        }
        Rectangle {
            x: 1
            anchors.bottom: parent.bottom
            width: parent.width - 2
            height: 1
            color: FaifoTheme.t.panelBorder
        }
    }

    Column {
        id: nodeBody
        x: preview.px(12)
        y: preview.px(54)
        width: parent.width - 2 * x
        spacing: preview.px(9)

        Row {
            spacing: preview.px(5)
            FaifoIcon {
                name: preview.node.icon
                box: preview.px(13)
                color: FaifoTheme.t.accentText
                anchors.verticalCenter: parent.verticalCenter
            }
            Caption { text: preview.node.context; color: FaifoTheme.t.accentText }
        }

        Text {
            width: parent.width
            text: preview.node.heading
            color: FaifoTheme.t.textMain
            font.family: FaifoTheme.fontFamily
            font.pixelSize: preview.px(17)
            font.weight: Font.DemiBold
            wrapMode: Text.WordWrap
        }

        Loader {
            width: parent.width
            sourceComponent: ({
                trails: trailsBody, note: noteBody, receipt: receiptBody,
                queue: queueBody, synced: receiptBody
            })[preview.node.kind]
        }
    }

    component NoteSummary: Rectangle {
        required property string title
        required property string detail

        width: parent.width
        height: summary.implicitHeight + preview.px(16)
        radius: preview.px(6)
        color: FaifoTheme.t.panelBgSubtle
        border.color: FaifoTheme.t.panelBorder
        Column {
            id: summary
            x: preview.px(8)
            y: preview.px(8)
            width: parent.width - 2 * x
            spacing: preview.px(3)
            Caption { width: parent.width; text: title; color: FaifoTheme.t.textMain; font.weight: Font.DemiBold }
            Caption { width: parent.width; text: detail; maximumLineCount: 2; elide: Text.ElideRight }
        }
    }

    Component {
        id: trailsBody
        Column {
            spacing: preview.px(8)
            Caption { text: "2 routes available offline" }
            TrailChoice { text: "Ember Ridge Loop"; detail: "5.8 km · saved today" }
            TrailChoice { text: "Copper Pine Pass"; detail: "8.2 km · saved" }
            FaifoButton {
                text: "Open trail"
                iconName: "chevron-right"
                variant: FaifoTheme.ButtonVariant.Primary
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: preview.advanced()
            }
        }
    }

    Component {
        id: noteBody
        Column {
            spacing: preview.px(8)
            Caption { width: parent.width; text: preview.trail + " · 09:42" }
            NoteSummary { title: "Category"; detail: "Trail conditions" }
            FaifoTextArea {
                id: fieldNote
                width: parent.width
                minimumLines: 2
                maximumLines: 2
                text: preview.savedNote
                Accessible.name: "Field observation"
            }
            FaifoButton {
                text: "Save offline"
                iconName: "check"
                enabled: fieldNote.text.trim() !== ""
                variant: FaifoTheme.ButtonVariant.Primary
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: preview.saved(fieldNote.text.trim())
            }
        }
    }

    Component {
        id: receiptBody
        Column {
            spacing: preview.px(9)
            FaifoBadge { text: preview.node.status; tone: FaifoTheme.BadgeTone.Success }
            NoteSummary { title: preview.trail; detail: preview.savedNote }
            Caption { width: parent.width; text: preview.node.detail }
            FaifoButton {
                text: preview.node.action
                iconName: "chevron-right"
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: preview.advanced()
            }
        }
    }

    Component {
        id: queueBody
        Column {
            spacing: preview.px(9)
            NoteSummary { title: "1 note ready to sync"; detail: preview.trail }
            Caption { width: parent.width; text: "Local copy retained after upload." }
            FaifoButton {
                text: "Sync now"
                variant: FaifoTheme.ButtonVariant.Primary
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: preview.advanced()
            }
        }
    }

    Item {
        id: nodeFooter
        anchors.bottom: parent.bottom
        width: parent.width
        height: preview.px(40)
        Rectangle { x: 1; width: parent.width - 2; height: 1; color: FaifoTheme.t.panelBorder }
        Caption {
            x: preview.px(12)
            anchors.verticalCenter: parent.verticalCenter
            text: preview.node.role
        }
        FaifoButton {
            anchors.right: parent.right
            anchors.rightMargin: preview.px(8)
            anchors.verticalCenter: parent.verticalCenter
            text: preview.current ? "Selected" : "Select"
            variant: FaifoTheme.ButtonVariant.Ghost
            controlSize: FaifoTheme.ControlSize.Small
            onClicked: preview.activated()
        }
    }
}
