import Faifo
import QtQuick
import Faifo as Kit

// Product file identities and recovery actions over the kit ChangedFiles recipe.
Rectangle {
    id: card
    required property var activity

    readonly property var recipe: activity.filesRecipe
    implicitHeight: list.implicitHeight + 2 * recipe.paddingBlock
    color: recipe.background
    border.color: recipe.border
    border.width: 1
    radius: recipe.radius
    Accessible.role: Accessible.Grouping
    Accessible.name: activity.files.length + " files changed"
    Column {
        id: list
        x: card.recipe.paddingInline
        y: card.recipe.paddingBlock
        width: parent.width - 2 * x
        Text {
            width: parent.width
            text: activity.files.length === 1 ? "1 file changed" : activity.files.length + " files changed"
            color: card.recipe.heading
            font.family: FaifoTheme.fontFamily
            font.pixelSize: card.recipe.titlePixels
            font.weight: card.recipe.titleWeight
            bottomPadding: card.recipe.paddingBlock
        }
        Repeater {
            model: activity.subtype === "fileChange" ? activity.files : []
            delegate: Item {
                id: fileRow
                required property var modelData
                objectName: "changedFileRow"
                width: parent.width
                height: fileLabel.implicitHeight + 2 * activity.filesRecipe.rowPaddingBlock
                Rectangle {
                    anchors.fill: parent
                    color: fileMouse.containsMouse ? activity.filesRecipe.rowHover : activity.filesRecipe.background
                }
                // A rename acts on where the file went; the source path is gone by design.
                readonly property string targetPath: modelData.destination || modelData.path || ""
                // Deleted or moved since the change: drawn in the danger colour and inert.
                readonly property bool missing: {
                    activity.host.pathStateRevision;
                    return activity.host.pathMissing(targetPath);
                }
                activeFocusOnTab: activity.expanded && !missing
                Accessible.role: Accessible.Link
                Accessible.name: (modelData.path || "Changed file") + (missing ? ", no longer exists" : "")
                Accessible.onPressAction: if (!missing)
                    activity.host.requestFileDiff(targetPath, activity.resourceEventCursor || 0)
                Keys.onReturnPressed: if (!missing)
                    activity.host.requestFileDiff(targetPath, activity.resourceEventCursor || 0)
                Text {
                    id: fileLabel
                    objectName: "changedFileLabel"
                    anchors.left: parent.left
                    anchors.right: fileCounts.left
                    anchors.rightMargin: FaifoTheme.px(8, FaifoTheme.zoom)
                    anchors.verticalCenter: parent.verticalCenter
                    text: (fileRow.modelData.operation ? fileRow.modelData.operation + " " : "") + activity.host.displayFilePath(fileRow.modelData.path || "") + (fileRow.modelData.destination ? " → " + activity.host.displayFilePath(fileRow.modelData.destination) : "")
                    color: fileRow.missing ? FaifoTheme.t.danger : activity.filesRecipe.name
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                    elide: Text.ElideMiddle
                }
                Row {
                    id: fileCounts
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: FaifoTheme.px(7, FaifoTheme.zoom)
                    visible: fileRow.modelData.known === true
                    Text {
                        objectName: "fileAdditions"
                        text: "+" + (fileRow.modelData.added || 0)
                        color: activity.filesRecipe.added
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                    }
                    Text {
                        objectName: "fileDeletions"
                        text: "-" + (fileRow.modelData.removed || 0)
                        color: activity.filesRecipe.removed
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                    }
                }

                MouseArea {
                    id: fileMouse
                    objectName: "changedFileMouseArea"
                    anchors.fill: parent
                    enabled: activity.visible && activity.enabled
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: fileRow.missing ? Qt.ArrowCursor : Qt.PointingHandCursor
                    onClicked: function (mouse) {
                        if (mouse.button === Qt.RightButton)
                            fileContextMenu.popup();
                        else if (!fileRow.missing)
                            activity.host.requestFileDiff(fileRow.targetPath, activity.resourceEventCursor || 0);
                    }
                }

                TranscriptFileMenu {
                    id: fileContextMenu
                    host: activity.host
                    targetPath: fileRow.targetPath
                    resourceEventCursor: activity.resourceEventCursor
                    missing: fileRow.missing
                }
                FaifoToolTip {
                    objectName: "ketToolTip"
                    visible: fileHover.hovered
                    text: activity.host.displayFilePath(fileRow.modelData.path || "") + (fileRow.missing ? " — no longer exists" : "")
                }
                HoverHandler {
                    id: fileHover
                }
            }
        }
    }
}
