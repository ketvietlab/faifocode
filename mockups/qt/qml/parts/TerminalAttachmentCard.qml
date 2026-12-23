// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// Terminal text waiting in the composer, as AgentAttachmentChip draws a file. A click opens
// exactly what the agent will read; the × or Delete removes it.
FocusScope {
    id: card

    required property var attachment // { name, detail, body }
    signal previewRequested()
    signal removeRequested()

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    width: px(248)
    height: px(72)
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: "Preview " + attachment.name + ", " + attachment.detail
    Accessible.description: "Press Delete to remove"
    Keys.onPressed: event => {
        if ([Qt.Key_Delete, Qt.Key_Backspace].includes(event.key)) {
            event.accepted = true
            card.removeRequested()
        } else if ([Qt.Key_Return, Qt.Key_Enter, Qt.Key_Space].includes(event.key)) {
            event.accepted = true
            card.previewRequested()
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: card.px(10)
        color: hover.hovered ? FaifoTheme.t.surfaceHover : FaifoTheme.t.surfaceRaised
        border.width: card.activeFocus ? 2 : 1
        border.color: card.activeFocus ? FaifoTheme.t.focusBorder
                                       : hover.hovered ? FaifoTheme.t.borderStrong : FaifoTheme.t.panelBorder
    }
    HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
    TapHandler { onTapped: card.previewRequested() }

    Rectangle {
        id: tile
        x: card.px(10)
        anchors.verticalCenter: parent.verticalCenter
        width: card.px(40)
        height: width
        radius: card.px(8)
        color: FaifoTheme.t.accentSubtle
        FaifoIcon {
            anchors.centerIn: parent
            name: "terminal"
            box: card.px(20)
            color: FaifoTheme.t.accentText
        }
    }
    Column {
        anchors.left: tile.right
        anchors.leftMargin: card.px(10)
        anchors.right: parent.right
        anchors.rightMargin: card.px(26)
        anchors.verticalCenter: parent.verticalCenter
        spacing: card.px(2)
        Text {
            width: parent.width
            text: card.attachment.name
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: FaifoTheme.t.textMain
            font.family: FaifoTheme.fontFamily
            font.pixelSize: card.px(13)
            font.weight: Font.Medium
        }
        Text {
            width: parent.width
            text: card.attachment.detail
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: FaifoTheme.t.textMuted
            font.family: FaifoTheme.fontFamily
            font.pixelSize: card.px(11)
        }
    }
    FaifoIconButton {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: card.px(2)
        controlSize: FaifoTheme.ControlSize.Small
        iconName: "close"
        text: "Remove attachment"
        opacity: hover.hovered || card.activeFocus ? 1 : 0
        onClicked: card.removeRequested()
    }
}
