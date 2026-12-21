// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// Where a note is written, under the lines it is about.
Rectangle {
    id: editor
    property string label
    property string actionText: "Add note"
    property alias text: area.text
    signal accepted(string text)
    signal canceled()
    function focusInput() { area.focusInput() }
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }

    implicitHeight: column.implicitHeight + px(20)
    radius: px(6)
    color: FaifoTheme.t.panelBg
    border.color: FaifoTheme.t.focusBorder

    Column {
        id: column
        x: editor.px(12)
        y: editor.px(10)
        width: parent.width - 2 * x
        spacing: editor.px(8)
        FlowText { width: parent.width; size: 12; text: editor.label }
        FaifoTextArea {
            id: area
            objectName: "reviewNoteText"
            width: parent.width
            minimumLines: 2
            maximumLines: 6
            placeholderText: "What should change here?"
            input.Accessible.name: "Note on " + editor.label
            input.Keys.onPressed: event => {
                if (event.key === Qt.Key_Escape) {
                    editor.canceled()
                    event.accepted = true
                } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                           && event.modifiers & (Qt.ControlModifier | Qt.MetaModifier)) {
                    if (area.text.trim())
                        editor.accepted(area.text)
                    event.accepted = true
                }
            }
        }
        Row {
            spacing: editor.px(8)
            FaifoButton {
                objectName: "reviewNoteSave"
                text: editor.actionText
                variant: FaifoTheme.ButtonVariant.Primary
                controlSize: FaifoTheme.ControlSize.Small
                enabled: area.text.trim() !== ""
                onClicked: editor.accepted(area.text)
            }
            FaifoButton {
                text: "Cancel"
                variant: FaifoTheme.ButtonVariant.Ghost
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: editor.canceled()
            }
        }
    }
}
