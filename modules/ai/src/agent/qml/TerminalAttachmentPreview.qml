import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo as Kit

// The exact text a terminal attachment adds to the message, before the user presses Send.
Kit.FaifoDialog {
    id: preview
    objectName: "terminalAttachmentPreview"

    // Not "body": that is where FaifoDialog puts its children.
    property string shownText: ""
    function px(value) { return Kit.FaifoTheme.px(value, Kit.FaifoTheme.zoom) }
    function show(path) {
        shownText = agentHost.terminalAttachmentText(path)
        open()
    }

    title: "Terminal output"
    width: parent ? Math.min(px(760), parent.width - 2 * recipe.margin) : px(760)
    // Program output, which can hold a password: kept only while it is shown.
    onClosed: shownText = ""

    Text {
        Layout.fillWidth: true
        text: preview.shownText.length > 0
              ? "The agent gets this text with your message. Check it for passwords and keys before you send."
              : "This text is no longer on this computer. Remove the attachment and send it from the terminal again."
        wrapMode: Text.Wrap
        color: Kit.FaifoTheme.t.textSecondary
        font.family: Kit.FaifoTheme.fontFamily
        font.pixelSize: preview.px(13)
    }
    Rectangle {
        Layout.fillWidth: true
        Layout.topMargin: preview.px(12)
        Layout.preferredHeight: Math.min(preview.px(380), preview.parent ? preview.parent.height * 0.6 : preview.px(380))
        visible: preview.shownText.length > 0
        radius: preview.px(8)
        color: Kit.FaifoTheme.t.pageBg
        border.color: Kit.FaifoTheme.t.panelBorder
        Basic.ScrollView {
            anchors.fill: parent
            anchors.margins: 1
            clip: true
            Basic.TextArea {
                objectName: "terminalAttachmentText"
                text: preview.shownText
                textFormat: TextEdit.PlainText
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.NoWrap
                color: Kit.FaifoTheme.t.textMain
                selectionColor: Kit.FaifoTheme.t.accentSubtle
                selectedTextColor: Kit.FaifoTheme.t.textMain
                font.family: agentHost.monoFontFamily
                font.pixelSize: preview.px(13)
                padding: preview.px(12)
                background: null
                Accessible.name: "Text the agent gets"
            }
        }
    }
    actions: [
        Kit.FaifoButton {
            objectName: "terminalAttachmentPreviewClose"
            text: "Close"
            onClicked: preview.close()
        }
    ]
}
