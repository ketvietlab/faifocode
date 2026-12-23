// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo

// The exact text a terminal attachment adds to the message, before the user presses Send.
FaifoDialog {
    id: preview

    property var attachment: null
    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function show(value) { attachment = value; open() }

    title: "Terminal output"
    width: parent ? Math.min(px(760), parent.width - 2 * recipe.margin) : px(760)

    Text {
        Layout.fillWidth: true
        text: "The agent gets this text with your message. Check it for passwords and keys before you send."
        wrapMode: Text.Wrap
        color: FaifoTheme.t.textSecondary
        font.family: FaifoTheme.fontFamily
        font.pixelSize: preview.px(13)
    }
    Rectangle {
        Layout.fillWidth: true
        Layout.topMargin: preview.px(12)
        Layout.preferredHeight: preview.px(380)
        radius: preview.px(8)
        color: FaifoTheme.t.pageBg
        border.color: FaifoTheme.t.panelBorder
        Basic.ScrollView {
            anchors.fill: parent
            anchors.margins: 1
            clip: true
            Basic.TextArea {
                text: preview.attachment ? preview.attachment.body : ""
                textFormat: TextEdit.PlainText
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.NoWrap
                color: FaifoTheme.t.textMain
                selectionColor: FaifoTheme.t.accentSubtle
                font.family: FaifoTheme.monoFontFamily
                font.pixelSize: preview.px(13)
                padding: preview.px(12)
                background: null
                Accessible.name: "Text the agent gets"
            }
        }
    }
    actions: [
        FaifoButton { text: "Close"; onClicked: preview.close() }
    ]
}
