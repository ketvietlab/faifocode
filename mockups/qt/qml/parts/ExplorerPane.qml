// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Ket
import KetPlusMock

// The explorer: the worktree's folders and files (Fixtures.explorer). Folders open and close
// here; a file reports fileActivated for its editor to open. Used by the editor (Files &
// Editor in KétPlus) and by a conversation's Editor view in KétPlus Pro.
Rectangle {
    id: pane

    required property var window
    // The file the editor shows, highlighted in the tree.
    property string current: ""
    property var openFolders: Fixtures.explorer.filter(f => f.folder && f.open).map(f => f.name)

    signal fileActivated(string name, string path)

    function px(value) { return KetTheme.px(value, KetTheme.zoom) }

    // A row shows when every folder above it is open.
    readonly property var visibleRows: {
        const result = []
        const closedAt = []
        for (const row of Fixtures.explorer) {
            while (closedAt.length && closedAt[closedAt.length - 1] >= row.depth)
                closedAt.pop()
            if (closedAt.length === 0) {
                result.push(row)
                if (row.folder && !openFolders.includes(row.name))
                    closedAt.push(row.depth)
            }
        }
        return result
    }

    color: KetTheme.t.sidebarBg

    Column {
        anchors.fill: parent

        KetPaneHeader {
            width: parent.width
            title: "EXPLORER"
            KetIconButton {
                controlSize: KetTheme.ControlSize.Small
                iconName: "refresh"
                text: "Refresh"
                onClicked: pane.window.notify("Explorer refreshed")
            }
        }

        Repeater {
            model: pane.visibleRows
            KetFileRow {
                required property var modelData
                width: parent.width
                text: modelData.root ? modelData.name.toUpperCase() : modelData.name
                folder: !!modelData.folder
                depth: modelData.depth
                status: modelData.status || ""
                checked: pane.openFolders.includes(modelData.name)
                active: !modelData.folder && pane.current === modelData.name
                onClicked: {
                    if (modelData.folder) {
                        pane.openFolders = checked
                            ? pane.openFolders.concat([modelData.name])
                            : pane.openFolders.filter(n => n !== modelData.name)
                    } else {
                        pane.fileActivated(modelData.name, modelData.path || "")
                    }
                }
            }
        }
    }

    Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: KetTheme.t.panelBorder }
}
