import Faifo
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo as Kit

Rectangle {
    id: attachmentChip
    required property var workspace
    required property var imagePreview
    readonly property var root: workspace
    readonly property var recipe: Kit.FaifoTheme.attachmentChipRecipe(Kit.FaifoTheme.dark, Kit.FaifoTheme.zoom, attachmentChipHover.hovered)
    objectName: "composerAttachmentChip"
    required property var modelData
    required property int index
    width: recipe.maxWidth
    height: recipe.height
    radius: recipe.radius
    color: recipe.background
    border.width: modelData.image && attachmentChipHover.hovered ? 1 : 0
    border.color: FaifoTheme.t.colorFocus
    Accessible.role: modelData.image ? Accessible.Button : Accessible.StaticText
    Accessible.name: modelData.image ? "Preview " + (modelData.name || "image") : (modelData.name || "Attachment")
    Accessible.onPressAction: attachmentChip.previewAttachment()
    function previewAttachment() {
        if (!modelData.image || !modelData.url)
            return;
        imagePreview.showImages([modelData.url], 0);
    }
    HoverHandler {
        id: attachmentChipHover
        enabled: !!modelData.image
    }
    RowLayout {
        id: chipRow
        anchors.fill: parent
        anchors.leftMargin: recipe.paddingInline
        anchors.rightMargin: recipe.paddingInline
        spacing: recipe.spacing
        Image {
            objectName: "composerAttachmentImage"
            visible: modelData.image
            source: modelData.image ? modelData.url : ""
            sourceSize.width: 56
            sourceSize.height: 56
            Layout.preferredWidth: recipe.iconSize
            Layout.preferredHeight: recipe.iconSize
            fillMode: Image.PreserveAspectCrop
        }
        Text {
            Layout.fillWidth: true
            text: modelData.name
            elide: Text.ElideMiddle
            color: recipe.text
            font.pixelSize: recipe.fontPixels
        }
        Basic.ToolButton {
            id: removeAttachmentButton
            objectName: "removeAttachmentButton"
            z: 2
            contentItem: Kit.FaifoIcon {
                name: Kit.FaifoTheme.iconForLucide("x")
                box: attachmentChip.recipe.iconSize
                color: attachmentChip.recipe.text
            }
            Layout.preferredWidth: FaifoTheme.px(24, FaifoTheme.zoom)
            Layout.preferredHeight: FaifoTheme.px(24, FaifoTheme.zoom)
            onClicked: agentHost.removeAttachment(index)
            FaifoToolTip {
                objectName: "ketToolTip"
                visible: removeAttachmentButton.hovered
                text: "Remove attachment"
            }
        }
    }
    MouseArea {
        id: attachmentPreviewArea
        objectName: "composerAttachmentPreviewArea"
        z: 1
        anchors.fill: parent
        anchors.rightMargin: removeAttachmentButton.width + chipRow.spacing + recipe.paddingInline
        enabled: !!modelData.image
        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: attachmentChip.previewAttachment()
    }
    FaifoToolTip {
        objectName: "ketToolTip"
        visible: modelData.image && attachmentChipHover.hovered && !removeAttachmentButton.hovered
        text: "Click to preview"
    }
}
