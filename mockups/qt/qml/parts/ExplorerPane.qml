// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo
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

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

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

    color: FaifoTheme.t.sidebarBg

    Column {
        anchors.fill: parent

        FaifoPaneHeader {
            width: parent.width
            title: "EXPLORER"
            FaifoIconButton {
                controlSize: FaifoTheme.ControlSize.Small
                iconName: "refresh"
                text: "Refresh"
                onClicked: pane.window.notify("Explorer refreshed")
            }
        }

        // The worktree's rows scroll under the header.
        Flickable {
            width: parent.width
            height: pane.height - y
            clip: true
            contentHeight: rows.height
            boundsBehavior: Flickable.StopAtBounds
            Basic.ScrollBar.vertical: Basic.ScrollBar { policy: Basic.ScrollBar.AsNeeded }

            Column {
                id: rows
                width: parent.width

                Repeater {
                    model: pane.visibleRows
                    FaifoFileRow {
                        required property var modelData
                        width: parent.width
                        text: modelData.root ? modelData.name.toUpperCase() : modelData.name
                        folder: !!modelData.folder
                        // The worktree's name has no icons, so its entries start under it.
                        iconsVisible: !modelData.root
                        depth: Math.max(0, modelData.depth - 1)
                        // As the app's explorer: a file keeps the folder's chevron slot free, so its icon
                        // and name line up with the folders beside it.
                        leftPadding: indent + (folder ? 0 : recipe.chevronSize + recipe.folderSpacing)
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

                        IndentGuides {
                            anchors.fill: parent
                            depth: parent.modelData.root ? 0 : parent.depth
                        }
                    }
                }
            }
        }
    }

    Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: FaifoTheme.t.panelBorder }
}
