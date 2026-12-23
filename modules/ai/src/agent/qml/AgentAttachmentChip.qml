import Faifo
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo as Kit

// A file waiting in the composer, drawn as a card: an image as its thumbnail, any other file as
// its icon, name and type. The × shows on hover or focus; Delete or Backspace removes it too.
FocusScope {
    id: attachmentChip
    required property var workspace
    required property var imagePreview
    required property var modelData
    required property int index
    readonly property var root: workspace
    readonly property bool image: !!modelData.image
    // Text of a terminal: its title is the command, while this app still knows it.
    readonly property bool terminal: modelData.kind === "terminal"
    readonly property string label: modelData.title || modelData.name || "Attachment"
    readonly property bool previewable: image || terminal
    // This image's part of a message on its way to a remote host: {progress} or {error}.
    readonly property var sending: (agentHost.imageSend.images || {})[modelData.path] || ({})
    readonly property bool uploading: !!agentHost.imageSend.active && sending.progress !== undefined
    readonly property string sendError: sending.error || ""
    // The host has the message and is answering; there is nothing left to take back.
    readonly property bool locked: agentHost.imageSend.phase === "submitting"
    readonly property bool hot: cardHover.hovered || activeFocus || removeAttachmentButton.hovered || uploading || sendError.length > 0
    // The extension as the card's type line ("PDF"); a name without one is a "File".
    readonly property string fileType: {
        if (terminal)
            return modelData.detail || "Terminal";
        const name = String(modelData.name || "");
        const dot = name.lastIndexOf(".");
        return dot > 0 && dot < name.length - 1 ? name.slice(dot + 1).toUpperCase() : "File";
    }
    readonly property string iconName: {
        if (terminal)
            return "terminal";
        const type = fileType.toLowerCase();
        if (["pdf", "md", "txt", "rtf", "doc", "docx", "csv", "tsv", "log"].indexOf(type) >= 0)
            return "file-text";
        if (["json", "js", "ts", "tsx", "jsx", "py", "cpp", "h", "hpp", "c", "swift", "qml", "rs", "go", "java", "kt", "rb", "sh", "yaml", "yml", "toml", "xml", "html", "css"].indexOf(type) >= 0)
            return "file-code";
        return "file";
    }
    objectName: "composerAttachmentChip"
    width: image ? FaifoTheme.px(72, FaifoTheme.zoom) : FaifoTheme.px(terminal ? 272 : 208, FaifoTheme.zoom)
    height: FaifoTheme.px(72, FaifoTheme.zoom)
    activeFocusOnTab: true
    Accessible.role: Accessible.Button
    Accessible.name: image ? "Preview " + (modelData.name || "image") : (terminal ? "Preview " : "") + label + ", " + fileType
    Accessible.description: sendError.length > 0 ? sendError + " Press Delete to remove"
                            : uploading ? "Sending, " + Math.round(sending.progress * 100) + "%. Press Delete to remove"
                            : "Press Delete to remove"
    Accessible.onPressAction: attachmentChip.previewAttachment()
    Keys.onPressed: event => {
        if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) {
            event.accepted = true;
            if (!locked)
                agentHost.removeAttachment(index);
        } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Space) && previewable) {
            event.accepted = true;
            previewAttachment();
        }
    }
    function previewAttachment() {
        if (terminal) {
            root.terminalPreview.show(modelData.path);
            return;
        }
        if (!modelData.image || !modelData.url)
            return;
        imagePreview.showImages([modelData.url], 0);
    }
    HoverHandler {
        id: cardHover
    }

    Rectangle {
        id: card
        anchors.fill: parent
        radius: FaifoTheme.px(10, FaifoTheme.zoom)
        color: attachmentChip.image ? FaifoTheme.t.panelBgSubtle : (cardHover.hovered ? FaifoTheme.t.surfaceHover : FaifoTheme.t.surfaceRaised)
        border.width: attachmentChip.activeFocus || attachmentChip.sendError.length > 0 ? 2 : 1
        border.color: attachmentChip.sendError.length > 0 ? FaifoTheme.t.danger : attachmentChip.activeFocus ? FaifoTheme.t.focusBorder : (cardHover.hovered ? FaifoTheme.t.borderStrong : FaifoTheme.t.panelBorder)
        clip: true

        // An image: its thumbnail fills the card, cropped to the square.
        Image {
            id: thumbnail
            objectName: "composerAttachmentImage"
            visible: attachmentChip.image
            anchors.fill: parent
            anchors.margins: card.border.width
            source: attachmentChip.image ? modelData.url : ""
            sourceSize.width: 160
            sourceSize.height: 160
            asynchronous: true
            fillMode: Image.PreserveAspectCrop
        }

        // Any other file: an icon tile, then the name over its type.
        Item {
            visible: !attachmentChip.image
            anchors.fill: parent
            anchors.leftMargin: FaifoTheme.px(10, FaifoTheme.zoom)
            anchors.rightMargin: FaifoTheme.px(26, FaifoTheme.zoom)
            Rectangle {
                id: iconTile
                anchors.verticalCenter: parent.verticalCenter
                width: FaifoTheme.px(40, FaifoTheme.zoom)
                height: width
                radius: FaifoTheme.px(8, FaifoTheme.zoom)
                color: FaifoTheme.t.accentSubtle
                Kit.FaifoIcon {
                    objectName: "composerAttachmentIcon"
                    anchors.centerIn: parent
                    name: Kit.FaifoTheme.iconForLucide(attachmentChip.iconName)
                    box: FaifoTheme.px(20, FaifoTheme.zoom)
                    color: FaifoTheme.t.accentText
                }
            }
            Column {
                anchors.left: iconTile.right
                anchors.leftMargin: FaifoTheme.px(10, FaifoTheme.zoom)
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: FaifoTheme.px(2, FaifoTheme.zoom)
                Text {
                    objectName: "composerAttachmentName"
                    width: parent.width
                    text: attachmentChip.label
                    textFormat: Text.PlainText
                    elide: Text.ElideMiddle
                    color: FaifoTheme.t.textMain
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
                    font.weight: Font.Medium
                }
                Text {
                    objectName: "composerAttachmentType"
                    width: parent.width
                    text: attachmentChip.fileType
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: FaifoTheme.t.textMuted
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.px(11, FaifoTheme.zoom)
                }
            }
        }
    }

    Kit.FaifoProgressBar {
        objectName: "composerAttachmentProgress"
        visible: attachmentChip.uploading
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: FaifoTheme.px(6, FaifoTheme.zoom)
        from: 0
        to: 1
        value: attachmentChip.uploading ? attachmentChip.sending.progress : 0
    }

    MouseArea {
        id: attachmentPreviewArea
        objectName: "composerAttachmentPreviewArea"
        anchors.fill: parent
        enabled: attachmentChip.previewable
        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: attachmentChip.previewAttachment()
    }

    Basic.ToolButton {
        id: removeAttachmentButton
        objectName: "removeAttachmentButton"
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: FaifoTheme.px(4, FaifoTheme.zoom)
        width: FaifoTheme.px(20, FaifoTheme.zoom)
        height: width
        opacity: attachmentChip.hot && !attachmentChip.locked ? 1 : 0
        enabled: opacity > 0
        focusPolicy: Qt.NoFocus
        Accessible.name: "Remove " + (modelData.name || "attachment")
        background: Rectangle {
            radius: width / 2
            color: removeAttachmentButton.hovered ? FaifoTheme.t.textMain : FaifoTheme.t.textSecondary
            border.width: 1
            border.color: FaifoTheme.t.panelBg
        }
        contentItem: Kit.FaifoIcon {
            name: Kit.FaifoTheme.iconForLucide("x")
            box: FaifoTheme.px(12, FaifoTheme.zoom)
            color: FaifoTheme.t.panelBg
        }
        onClicked: agentHost.removeAttachment(index)
        FaifoToolTip {
            objectName: "ketToolTip"
            visible: removeAttachmentButton.hovered
            text: "Remove attachment"
        }
    }
    FaifoToolTip {
        objectName: "ketToolTip"
        visible: cardHover.hovered && !removeAttachmentButton.hovered
        text: attachmentChip.sendError.length > 0 ? attachmentChip.sendError : attachmentChip.previewable ? "Click to preview" : (modelData.name || "")
    }
}
