import Faifo
import QtQuick
import Faifo as Kit

// Shared compact card for incoming and outgoing agent/team messages, and closed questions.
Rectangle {
    id: note
    required property string label
    required property string details
    required property string message
    required property string state
    property string iconName: "send"
    property color iconColor: state === "failed" ? FaifoTheme.t.danger : FaifoTheme.t.accentText

    objectName: "transcriptAgentNote"
    implicitHeight: noteRow.implicitHeight + FaifoTheme.px(20, FaifoTheme.zoom)
    radius: FaifoTheme.px(6, FaifoTheme.zoom)
    color: FaifoTheme.t.panelBgSubtle
    border.color: FaifoTheme.t.panelBorder
    Accessible.role: Accessible.StaticText
    Accessible.name: label + ". " + details + (message.length > 0 ? ". " + message : "")

    function escaped(text) {
        return text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/\n/g, "<br>");
    }

    property bool externallyManagedExpansion: false
    property bool expanded: false
    property bool hasExtraContent: false
    property bool expandBody: true
    readonly property int previewLines: 4
    readonly property bool overlong: body.contentHeight > previewHeight + 1 || hasExtraContent
    readonly property real previewHeight: noteMetrics.height * previewLines
    property var taskIds: []
    signal taskRequested(string taskId)
    signal copyRequested(string selection)
    signal toggleRequested

    Column {
        id: noteRow
        x: FaifoTheme.px(14, FaifoTheme.zoom)
        y: FaifoTheme.px(10, FaifoTheme.zoom)
        width: parent.width - 2 * x
        spacing: FaifoTheme.px(6, FaifoTheme.zoom)
        Row {
            width: parent.width
            spacing: FaifoTheme.px(8, FaifoTheme.zoom)
            Kit.FaifoIcon {
                name: note.iconName
                box: FaifoTheme.px(14, FaifoTheme.zoom)
                color: note.iconColor
            }
            Text {
                objectName: "transcriptAgentNoteText"
                width: parent.width - FaifoTheme.px(22, FaifoTheme.zoom)
                wrapMode: Text.Wrap
                text: "<b>" + note.escaped(note.label) + "</b>" + (note.details ? "&nbsp;&nbsp;" + note.escaped(note.details) : "")
                textFormat: Text.StyledText
                color: FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
            }
        }
        TextEdit {
            id: body
            objectName: "transcriptAgentNoteBody"
            width: parent.width
            height: note.expanded && note.expandBody ? contentHeight : Math.min(contentHeight, note.previewHeight)
            clip: true
            text: note.message
            textFormat: TextEdit.PlainText
            wrapMode: TextEdit.Wrap
            Keys.onShortcutOverride: event => event.accepted = (event.matches(StandardKey.Copy) && selectedText.length > 0) || event.matches(StandardKey.SelectAll)
            Keys.onPressed: event => {
                if (event.matches(StandardKey.Copy) && selectedText.length > 0) {
                    note.copyRequested(selectedText);
                    event.accepted = true;
                }
            }
            readOnly: true
            selectByMouse: true
            persistentSelection: true
            color: FaifoTheme.t.textSecondary
            selectionColor: FaifoTheme.t.accent
            selectedTextColor: FaifoTheme.t.actionPrimaryInk
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
        }
        Flickable {
            width: parent.width
            height: visible ? taskActions.implicitHeight : 0
            visible: note.taskIds.length > 0 && !note.expanded
            contentWidth: taskActions.implicitWidth
            contentHeight: height
            clip: true
            flickableDirection: Flickable.HorizontalFlick
            Row {
                id: taskActions
                spacing: FaifoTheme.px(6, FaifoTheme.zoom)
                Repeater {
                    model: note.taskIds
                    Kit.FaifoButton {
                        required property string modelData
                        objectName: "transcriptTeamBlockOpenTask"
                        text: "Open " + modelData
                        variant: Kit.FaifoTheme.ButtonVariant.Ghost
                        controlSize: Kit.FaifoTheme.ControlSize.Small
                        onClicked: note.taskRequested(modelData)
                    }
                }
            }
        }
        Kit.FaifoButton {
            objectName: "transcriptAgentNoteExpand"
            visible: note.overlong
            height: visible ? implicitHeight : 0
            text: note.expanded ? "Collapse" : "Expand"
            Accessible.name: text + " " + note.label
            variant: Kit.FaifoTheme.ButtonVariant.Ghost
            controlSize: Kit.FaifoTheme.ControlSize.Small
            onClicked: {
                if (note.externallyManagedExpansion)
                    note.toggleRequested();
                else
                    note.expanded = !note.expanded;
            }
        }
    }
    FontMetrics {
        id: noteMetrics
        font.family: FaifoTheme.fontFamily
        font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
    }
}
