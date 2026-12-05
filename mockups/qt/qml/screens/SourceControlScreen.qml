// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import KetPlusMock

// Source Control: the repository's changes and staged changes, and the selected file's diff.
// Git commands stay in the terminal.
Item {
    id: screen

    required property var window
    // The change list, as wide as the Explorer.
    property real listWidth: px(248)
    property string selected: Fixtures.gitChanges[0].name
    readonly property var selectedFile: Fixtures.gitChanges.concat(Fixtures.gitStaged).find(file => file.name === selected)
    property int mode: 0 // 0 inline, 1 side by side (shown inline in the mock)

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    // A section heading as VS Code's: a chevron, the title in small capitals and the count.
    component Section: Item {
        id: section
        property string title
        property int count
        property bool open: true
        width: parent.width
        height: screen.px(24)
        Basic.AbstractButton {
            id: sectionButton
            anchors.fill: parent
            hoverEnabled: true
            onClicked: section.open = !section.open
            Accessible.name: section.title
            background: Rectangle { color: sectionButton.hovered ? FaifoTheme.t.surfaceHover : "transparent" }
            contentItem: Item {
                FaifoIcon { x: screen.px(8); width: screen.px(16); anchors.verticalCenter: parent.verticalCenter; name: section.open ? "chevron-down" : "chevron-right"; box: screen.px(12); color: FaifoTheme.t.textMuted }
                Text { x: screen.px(28); anchors.verticalCenter: parent.verticalCenter; text: section.title.toUpperCase(); color: FaifoTheme.t.textMain; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(11); font.weight: Font.DemiBold; font.letterSpacing: screen.px(0.4) }
                FaifoBadge { anchors.right: parent.right; anchors.rightMargin: screen.px(10); anchors.verticalCenter: parent.verticalCenter; text: section.count }
            }
        }
    }

    // Changed files as the Explorer's tree: folders from their paths, a folder with a single
    // subfolder and no files compacted into "src / agent / qml", files under their folder. A
    // folder takes the strongest change below it for its dot (D, then A or U, then M).
    property var closedFolders: []
    function treeRows(files, section) {
        const root = { dirs: {}, files: [] }
        for (const file of files) {
            let node = root
            for (const part of file.path.split("/").filter(part => part !== ""))
                node = node.dirs[part] = node.dirs[part] || { dirs: {}, files: [] }
            node.files.push(file)
        }
        const rows = []
        const rank = { D: 3, A: 2, U: 2, M: 1, R: 1 }
        const toneOf = node => {
            let tone = ""
            for (const file of node.files)
                if ((rank[file.status || "M"] || 0) > (rank[tone] || 0)) tone = file.status || "M"
            for (const name of Object.keys(node.dirs)) {
                const inner = toneOf(node.dirs[name])
                if ((rank[inner] || 0) > (rank[tone] || 0)) tone = inner
            }
            return tone
        }
        const walk = (node, depth, path) => {
            for (const name of Object.keys(node.dirs).sort()) {
                let child = node.dirs[name]
                let label = name
                let key = path + "/" + name
                while (child.files.length === 0 && Object.keys(child.dirs).length === 1) {
                    const only = Object.keys(child.dirs)[0]
                    label += " / " + only
                    key += "/" + only
                    child = child.dirs[only]
                }
                const open = !screen.closedFolders.includes(section + key)
                rows.push({ folder: true, name: label, depth: depth, key: section + key, open: open, tone: toneOf(child) })
                if (open)
                    walk(child, depth + 1, key)
            }
            for (const file of node.files)
                rows.push({ folder: false, name: file.name, depth: depth, status: file.status || "M" })
        }
        walk(root, 0, "")
        return rows
    }

    component ChangeTree: Column {
        property var files: []
        property string section
        width: parent.width
        Repeater {
            model: screen.treeRows(parent.files, parent.section)
            TreeRow {
                required property var modelData
                width: parent.width
                text: modelData.name
                folder: modelData.folder
                depth: modelData.depth
                status: modelData.folder ? "" : modelData.status
                changesInside: modelData.folder
                changeTone: modelData.tone || ""
                checked: modelData.folder && modelData.open
                active: !modelData.folder && screen.selected === modelData.name
                onClicked: {
                    if (modelData.folder)
                        screen.closedFolders = modelData.open
                            ? screen.closedFolders.concat([modelData.key])
                            : screen.closedFolders.filter(key => key !== modelData.key)
                    else
                        screen.selected = modelData.name
                }
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: screen.listWidth
            color: FaifoTheme.t.sidebarBg

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                FaifoPaneHeader {
                    Layout.fillWidth: true
                    title: "SOURCE CONTROL"
                    FaifoIconButton { controlSize: FaifoTheme.ControlSize.Small; iconName: "refresh"; text: "Refresh"; onClicked: screen.window.notify("Status refreshed") }
                }

                // The repository and its branch on one line, as the explorer's root.
                Row {
                    Layout.fillWidth: true
                    Layout.leftMargin: screen.px(8)
                    Layout.topMargin: screen.px(4)
                    Layout.bottomMargin: screen.px(4)
                    spacing: screen.px(6)
                    Text { text: screen.window.repository.toUpperCase(); color: FaifoTheme.t.textMain; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(11); font.weight: Font.DemiBold; font.letterSpacing: screen.px(0.4) }
                    FaifoIcon { name: "branch"; box: screen.px(12); color: FaifoTheme.t.textMuted; anchors.verticalCenter: parent.verticalCenter }
                    Text { text: "develop"; color: FaifoTheme.t.textMuted; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(12); anchors.verticalCenter: parent.verticalCenter }
                }

                Flickable {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentHeight: changeColumn.height
                    boundsBehavior: Flickable.StopAtBounds
                    Basic.ScrollBar.vertical: Basic.ScrollBar { policy: Basic.ScrollBar.AsNeeded }
                    Column {
                        id: changeColumn
                        width: parent.width
                        Section { id: staged; title: "Staged Changes"; count: Fixtures.gitStaged.length }
                        ChangeTree { visible: staged.open; files: Fixtures.gitStaged; section: "staged" }
                        Section { id: changes; title: "Changes"; count: Fixtures.gitChanges.length }
                        ChangeTree { visible: changes.open; files: Fixtures.gitChanges; section: "changes" }
                    }
                }

                Column {
                    Layout.fillWidth: true
                    Layout.margins: screen.px(14)
                    spacing: screen.px(10)
                    Text { text: "Run Git commands in the terminal"; color: FaifoTheme.t.textMuted; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(12) }
                    FaifoButton { text: "Open terminal"; iconName: "terminal"; onClicked: screen.window.notify("Terminal opened in develop") }
                }
            }

            Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: FaifoTheme.t.panelBorder }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                spacing: 0
                FaifoTabBar {
                    Layout.fillWidth: true
                    FaifoTabButton { text: screen.selected + "  ·  Working tree"; iconName: "compare"; width: implicitWidth }
                }
                FaifoButton {
                    text: "Open file"
                    iconName: "arrow-up-right"
                    variant: FaifoTheme.ButtonVariant.Ghost
                    controlSize: FaifoTheme.ControlSize.Small
                    onClicked: screen.window.openFile(screen.selected)
                }
                Item { width: screen.px(8) }
            }

            FaifoBreadcrumb {
                Layout.fillWidth: true
                path: screen.selectedFile ? screen.selectedFile.path.split("/") : []
                FaifoSegmentedControl {
                    options: ["Inline", "Side by side"]
                    currentIndex: screen.mode
                    onActivated: index => screen.mode = index
                }
            }

            Basic.ScrollView {
                id: scroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: availableWidth

                Column {
                    width: scroll.availableWidth
                    Item {
                        width: parent.width
                        height: screen.px(46)
                        Text { x: screen.px(20); anchors.verticalCenter: parent.verticalCenter; text: "Working tree · develop"; color: FaifoTheme.t.textSecondary; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(13) }
                        Row {
                            anchors.right: parent.right
                            anchors.rightMargin: screen.px(20)
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: screen.px(8)
                            Text { text: "+" + (screen.selectedFile ? screen.selectedFile.added : 0); color: FaifoTheme.t.success; font.family: FaifoTheme.monoFontFamily; font.pixelSize: screen.px(14) }
                            Text { text: "−" + (screen.selectedFile ? screen.selectedFile.removed : 0); color: FaifoTheme.t.danger; font.family: FaifoTheme.monoFontFamily; font.pixelSize: screen.px(14) }
                        }
                    }
                    FaifoDiffView {
                        id: diff
                        width: parent.width
                        lines: parseUnified(screen.selectedFile ? screen.selectedFile.diff : "")
                    }
                    Item {
                        width: parent.width
                        height: screen.px(48)
                        Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
                        Row {
                            x: screen.px(20)
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: screen.px(8)
                            FaifoIcon { name: "check"; box: screen.px(12); color: FaifoTheme.t.textMuted; anchors.verticalCenter: parent.verticalCenter }
                            Text { text: "End of changes"; color: FaifoTheme.t.textMuted; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(13) }
                        }
                        FaifoButton {
                            anchors.right: parent.right
                            anchors.rightMargin: screen.px(12)
                            anchors.verticalCenter: parent.verticalCenter
                            text: "Open full file"
                            iconName: "arrow-up-right"
                            variant: FaifoTheme.ButtonVariant.Ghost
                            onClicked: screen.window.openFile(screen.selected)
                        }
                    }
                }
            }
        }
    }
}
