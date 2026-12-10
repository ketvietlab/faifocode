import Faifo
import QtQuick
import QtQuick.Controls.Basic as Basic

// Recovery actions for one changed file. A missing file can still be copied to find it again.
Basic.Menu {
    id: fileMenu
    required property var host
    required property string targetPath
    required property bool missing
    property var resourceEventCursor: 0

    objectName: "changedFileContextMenu"
    padding: FaifoTheme.px(5, FaifoTheme.zoom)
    margins: 8
    font.family: FaifoTheme.fontFamily
    font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
    background: Rectangle {
        implicitWidth: FaifoTheme.px(190, FaifoTheme.zoom)
        implicitHeight: FaifoTheme.px(112, FaifoTheme.zoom)
        color: FaifoTheme.t.panelBg || FaifoTheme.t.surfaceRaised
        border.color: FaifoTheme.t.borderStrong || FaifoTheme.t.panelBorder
        border.width: 1
        radius: FaifoTheme.px(7, FaifoTheme.zoom)
    }
    Basic.MenuItem {
        objectName: "copyChangedFilePathAction"
        text: "Copy Path"
        onTriggered: fileMenu.host.copyText(fileMenu.host.absoluteFilePath(fileMenu.targetPath))
    }
    Basic.MenuItem {
        objectName: "revealChangedFileAction"
        text: fileMenu.host.revealFileActionText()
        enabled: !fileMenu.missing
        onTriggered: fileMenu.host.revealFile(fileMenu.targetPath)
    }
    Basic.MenuItem {
        objectName: "openChangedFileAction"
        text: "Open File"
        enabled: !fileMenu.missing || fileMenu.resourceEventCursor > 0
        onTriggered: {
            if (fileMenu.resourceEventCursor > 0)
                fileMenu.host.openTranscriptFileLink(encodeURIComponent(fileMenu.targetPath), fileMenu.resourceEventCursor);
            else
                fileMenu.host.openRelativeFile(fileMenu.targetPath);
        }
    }
}
