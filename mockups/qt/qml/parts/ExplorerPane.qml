// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo
import KetPlusMock

// The explorer: the worktree's folders and files (Fixtures.explorer) as a compact tree
// (TreeRow): 22 px rows, indent guides, Git status on the names, and a dot on folders that
// hold changes. The worktree's name heads the tree on its own. Folders open and close here; a
// file reports fileActivated for its editor to open. Used by the editor (Files & Editor in
// KétPlus) and by a conversation's Editor view in KétPlus Pro.
Rectangle {
    id: pane

    required property var window
    // The file the editor shows, highlighted in the tree.
    property string current: ""

    signal fileActivated(string name, string path)

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    // Each fixture row with its folder path as a key, and for a folder the strongest Git
    // change below it (D, then A or U, then M).
    readonly property var rows: {
        const result = []
        const stack = []
        const rank = { D: 3, A: 2, U: 2, M: 1, R: 1 }
        for (const row of Fixtures.explorer) {
            if (row.root)
                continue
            const depth = row.depth - 1
            stack.length = depth
            const key = stack.concat([row.name]).join("/")
            if (row.folder)
                stack.push(row.name)
            result.push(Object.assign({ key: key, level: depth, tone: "" }, row))
        }
        for (let i = 0; i < result.length; ++i) {
            if (!result[i].folder)
                continue
            let tone = ""
            for (let j = i + 1; j < result.length && result[j].level > result[i].level; ++j) {
                const s = result[j].status || ""
                if ((rank[s] || 0) > (rank[tone] || 0))
                    tone = s
            }
            result[i].tone = tone
        }
        return result
    }
    readonly property string rootName: (Fixtures.explorer.find(r => r.root) || { name: "" }).name
    property var openFolders: rows.filter(r => r.folder && r.open).map(r => r.key)

    // A row shows when every folder above it is open.
    readonly property var visibleRows: {
        const result = []
        let closedAt = -1
        for (const row of rows) {
            if (closedAt >= 0 && row.level > closedAt)
                continue
            closedAt = -1
            result.push(row)
            if (row.folder && !openFolders.includes(row.key))
                closedAt = row.level
        }
        return result
    }

    color: FaifoTheme.t.sidebarBg

    Column {
        id: header
        width: parent.width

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

        // The worktree's name alone: no chevron or icon, the entries start under it.
        Basic.AbstractButton {
            id: rootRow
            width: parent.width
            implicitHeight: pane.px(24)
            checkable: true
            checked: true
            hoverEnabled: true
            Accessible.name: pane.rootName
            background: Rectangle { color: rootRow.hovered ? FaifoTheme.t.surfaceHover : "transparent" }
            contentItem: Text {
                leftPadding: pane.px(8)
                verticalAlignment: Text.AlignVCenter
                text: pane.rootName.toUpperCase()
                elide: Text.ElideMiddle
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: pane.px(11)
                font.weight: Font.DemiBold
                font.letterSpacing: pane.px(0.4)
            }
        }
    }

    ListView {
        id: tree
        objectName: "explorerTree"
        visible: rootRow.checked
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
        width: parent.width
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: pane.visibleRows
        Basic.ScrollBar.vertical: Basic.ScrollBar { policy: Basic.ScrollBar.AsNeeded }
        delegate: TreeRow {
            required property var modelData
            width: ListView.view.width
            text: modelData.name
            depth: modelData.level
            folder: !!modelData.folder
            status: modelData.status || ""
            changesInside: modelData.tone !== ""
            changeTone: modelData.tone
            muted: !!modelData.ignored
            checked: pane.openFolders.includes(modelData.key)
            active: !modelData.folder && pane.current === modelData.name
            onClicked: {
                if (modelData.folder) {
                    pane.openFolders = checked
                        ? pane.openFolders.concat([modelData.key])
                        : pane.openFolders.filter(k => k !== modelData.key)
                } else {
                    pane.fileActivated(modelData.name, modelData.path || "")
                }
            }
        }
    }

    Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: FaifoTheme.t.panelBorder }
}
