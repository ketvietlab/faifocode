import Faifo
import QtQuick
import QtQuick.Controls.Basic as Basic

Grid {
    id: root

    required property var sources

    property var host: null
    property int maximumVisible: 3
    property bool showUnavailable: true
    property string unavailableText: "Image unavailable"
    readonly property int imageCount: sources ? sources.length : 0
    readonly property int visibleCount: Math.min(imageCount, maximumVisible)
    readonly property int remainingCount: imageCount - visibleCount
    readonly property int tileCount: visibleCount + (remainingCount > 0 ? 1 : 0)
    signal expanded()
    property bool largePreview: false
    readonly property real thumbnailSide: FaifoTheme.px(largePreview ? 360 : 120, FaifoTheme.zoom)
    readonly property real thumbnailHeight: FaifoTheme.px(largePreview ? 225 : 78, FaifoTheme.zoom)
    readonly property real gap: FaifoTheme.px(8, FaifoTheme.zoom)
    readonly property real preferredWidth: tileCount * thumbnailSide + Math.max(0, tileCount - 1) * gap

    signal imageClicked(url source)

    visible: imageCount > 0
    columns: Math.max(1, Math.min(tileCount,
                     Math.floor((width + gap) / (thumbnailSide + gap))))
    columnSpacing: gap
    rowSpacing: gap
    // Fixed cells reserve space before decoding and while delegates are recreated.
    // Source aspect ratio never changes transcript geometry; the viewer uses the original.
    readonly property real cellSide: Math.min(thumbnailSide, Math.max(0, width))
    readonly property real cellHeight: cellSide * thumbnailHeight / thumbnailSide
    height: tileCount > 0 ? Math.ceil(tileCount / columns) * (cellHeight + gap) - gap : 0

    Repeater {
        model: root.sources ? root.sources.slice(0, root.maximumVisible) : []

        delegate: Rectangle {
            id: imageFrame
            required property int index
            required property string modelData
            // An image on another machine: {source, reason, loading}, read again as it arrives.
            readonly property var machineImage: {
                if (modelData.indexOf("faifocode-machine-image:") !== 0 || !root.host || !root.host.machineImage)
                    return null;
                void root.host.machineImageRevision;
                return root.host.machineImage(modelData);
            }
            readonly property string note: !machineImage ? root.unavailableText : machineImage.loading ? "Loading image…" : machineImage.reason || root.unavailableText
            objectName: "messageAttachmentFrame"
            activeFocusOnTab: visible
            Accessible.role: Accessible.Button
            Accessible.name: "Open image " + (index + 1) + " of " + root.imageCount
            Accessible.description: machineImage ? (machineImage.reason || root.host.imageCaption(modelData)) : modelData.split("/").pop()
            Accessible.onPressAction: root.imageClicked(modelData)
            Keys.onReturnPressed: root.imageClicked(modelData)
            Keys.onSpacePressed: root.imageClicked(modelData)
            visible: attachmentImage.status === Image.Loading
                     || attachmentImage.status === Image.Ready
                     || root.showUnavailable
            width: root.cellSide
            height: root.cellHeight
            radius: FaifoTheme.px(8, FaifoTheme.zoom)
            color: FaifoTheme.t.interactiveBg
            border.width: 1
            border.color: imageHover.hovered || activeFocus ? FaifoTheme.t.colorFocus : FaifoTheme.t.panelBorder
            clip: true

            Image {
                id: attachmentImage
                objectName: "messageAttachmentImage"
                anchors.fill: parent
                anchors.margins: 1
                source: imageFrame.machineImage ? imageFrame.machineImage.source : imageFrame.modelData
                fillMode: Image.PreserveAspectCrop
                horizontalAlignment: Image.AlignHCenter
                autoTransform: true
                asynchronous: true
                cache: false
                sourceSize.width: Math.ceil(root.cellSide * 2)
                sourceSize.height: Math.ceil(root.cellHeight * 2)
            }

            Text {
                anchors.centerIn: parent
                width: parent.width - FaifoTheme.px(8, FaifoTheme.zoom)
                height: Math.min(implicitHeight, parent.height - FaifoTheme.px(8, FaifoTheme.zoom))
                visible: root.showUnavailable && (attachmentImage.status === Image.Error || (imageFrame.machineImage && attachmentImage.status === Image.Null))
                objectName: "messageAttachmentUnavailable"
                text: imageFrame.note
                color: FaifoTheme.t.textMuted
                font.family: FaifoTheme.fontFamily
                font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                wrapMode: Text.Wrap
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
            }

            HoverHandler {
                id: imageHover
                cursorShape: Qt.PointingHandCursor
            }
            TapHandler {
                onTapped: {
                    if (attachmentImage.status === Image.Error || (imageFrame.machineImage && !imageFrame.machineImage.source.toString()))
                        return;
                    root.imageClicked(imageFrame.modelData);
                }
            }
        }
    }
    Basic.Button {
        id: moreButton
        objectName: "expandMessageImages"
        visible: root.remainingCount > 0
        width: root.cellSide
        height: root.cellHeight
        text: "+" + root.remainingCount
        Accessible.name: "Show " + root.remainingCount + " more images"
        onClicked: {
            root.maximumVisible = 2147483647;
            root.expanded();
        }
        contentItem: Text {
            text: moreButton.text
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: FaifoTheme.px(8, FaifoTheme.zoom)
            color: moreButton.hovered ? FaifoTheme.t.interactiveHover : FaifoTheme.t.interactiveBg
            border.width: 1
            border.color: moreButton.activeFocus ? FaifoTheme.t.colorFocus : FaifoTheme.t.panelBorder
        }
    }

}
