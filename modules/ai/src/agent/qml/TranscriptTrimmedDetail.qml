import Faifo
import QtQuick
import Faifo as Kit

// The mock's note above a turn's end when history retention reduced its detail: what went,
// and the way to the setting that decides it.
Rectangle {
    id: note
    required property string message
    required property var host

    objectName: "transcriptTrimmedDetail"
    implicitHeight: noteColumn.implicitHeight + FaifoTheme.px(20, FaifoTheme.zoom)
    radius: FaifoTheme.px(6, FaifoTheme.zoom)
    color: FaifoTheme.t.panelBgSubtle
    border.color: FaifoTheme.t.panelBorder
    Accessible.role: Accessible.StaticText
    Accessible.name: "Detail trimmed. " + message

    Column {
        id: noteColumn
        x: FaifoTheme.px(14, FaifoTheme.zoom)
        y: FaifoTheme.px(10, FaifoTheme.zoom)
        width: parent.width - 2 * x
        spacing: FaifoTheme.px(8, FaifoTheme.zoom)
        Row {
            width: parent.width
            spacing: FaifoTheme.px(8, FaifoTheme.zoom)
            Kit.FaifoIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: "archive"
                box: FaifoTheme.px(14, FaifoTheme.zoom)
                color: FaifoTheme.t.textMuted
            }
            Text {
                objectName: "transcriptTrimmedDetailText"
                width: parent.width - FaifoTheme.px(22, FaifoTheme.zoom)
                wrapMode: Text.Wrap
                // The message is the desktop's own wording, but still escaped for StyledText.
                text: "<b>Detail trimmed</b>&nbsp;&nbsp;" + note.message.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
                textFormat: Text.StyledText
                color: FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
            }
        }
        Kit.FaifoButton {
            objectName: "transcriptStorageSettings"
            x: FaifoTheme.px(22, FaifoTheme.zoom)
            text: "Storage settings"
            variant: Kit.FaifoTheme.ButtonVariant.Ghost
            controlSize: Kit.FaifoTheme.ControlSize.Small
            onClicked: note.host.requestSettings("storage")
        }
    }
}
