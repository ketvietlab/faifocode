import Faifo
import QtQuick
import Faifo as Kit

// ADR 2026-12-29: the handover a team's leader started a round with, read when opened.
Rectangle {
    id: card
    required property int round
    required property var host
    property bool open: false
    property string handover: ""

    objectName: "transcriptHandoverCard"
    implicitHeight: cardColumn.implicitHeight + FaifoTheme.px(16, FaifoTheme.zoom)
    radius: FaifoTheme.px(6, FaifoTheme.zoom)
    color: FaifoTheme.t.panelBgSubtle
    border.color: FaifoTheme.t.panelBorder

    Connections {
        target: card.host
        function onTeamHandoverRead(round, text) {
            if (round === card.round)
                card.handover = text;
        }
    }

    Column {
        id: cardColumn
        x: FaifoTheme.px(8, FaifoTheme.zoom)
        y: FaifoTheme.px(8, FaifoTheme.zoom)
        width: parent.width - 2 * x
        spacing: FaifoTheme.px(6, FaifoTheme.zoom)
        Kit.FaifoButton {
            objectName: "transcriptHandoverToggle"
            text: (card.open ? "▾ " : "▸ ") + "Handover from round " + card.round
            variant: Kit.FaifoTheme.ButtonVariant.Ghost
            controlSize: Kit.FaifoTheme.ControlSize.Small
            onClicked: {
                card.open = !card.open;
                if (card.open && card.handover.length === 0)
                    card.host.readTeamHandover(card.round);
            }
        }
        TextEdit {
            objectName: "transcriptHandoverText"
            visible: card.open
            height: visible ? implicitHeight : 0
            width: parent.width
            readOnly: true
            selectByMouse: true
            activeFocusOnTab: true
            wrapMode: TextEdit.Wrap
            textFormat: TextEdit.PlainText
            text: card.handover.length > 0 ? card.handover : "Reading…"
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
            Accessible.name: "Handover from round " + card.round
        }
    }
}
