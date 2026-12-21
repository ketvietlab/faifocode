// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import FaifoCodeMock

// Source Control: the repository's changes and staged changes, and the selected file's diff.
// Git commands stay in the terminal. With a `review` model the diff takes notes that go to a
// conversation (DiffReviewPane); Lite has no conversations and shows the plain diff.
Item {
    id: screen

    required property var window
    // The change list, as wide as the Explorer.
    property real listWidth: px(248)
    // Without room for the list, the files are a menu over the diff.
    property bool listShown: true
    property string branch: "develop"
    property var review: null
    property string reviewKey: ""
    property bool worktreeGone: false
    // The worktree's own changes when the review model has them; the shared sample otherwise.
    readonly property var reviewSet: review && reviewKey ? review.setOf(reviewKey) : null
    readonly property var changedFiles: reviewSet ? reviewSet.files.filter(file => !file.staged) : Fixtures.gitChanges
    readonly property var stagedFiles: reviewSet ? reviewSet.files.filter(file => file.staged) : Fixtures.gitStaged
    readonly property var allFiles: changedFiles.concat(stagedFiles)
    readonly property bool unchanged: !!reviewSet && allFiles.length === 0
    property string selected: Fixtures.gitChanges[0].name
    readonly property var selectedFile: allFiles.find(file => file.name === selected)
    // Another worktree, or a file that left the diff: show the first change instead.
    onAllFilesChanged: if (!selectedFile && allFiles.length) selected = allFiles[0].name
    readonly property alias reviewPane: reviewLoader.item
    property int mode: 0 // 0 inline, 1 side by side (shown inline in the mock)

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    component Section: Item {
        property string title
        property int count
        property bool open: true
        width: parent.width
        height: screen.px(34)
        Basic.AbstractButton {
            anchors.fill: parent
            onClicked: parent.open = !parent.open
            background: null
            contentItem: Item {
                FaifoIcon { x: screen.px(12); anchors.verticalCenter: parent.verticalCenter; name: open ? "chevron-down" : "chevron-right"; box: screen.px(12); color: FaifoTheme.t.textMuted }
                Text { x: screen.px(30); anchors.verticalCenter: parent.verticalCenter; text: title; color: FaifoTheme.t.textSecondary; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(13); font.weight: Font.Medium }
                FaifoBadge { anchors.right: parent.right; anchors.rightMargin: screen.px(12); anchors.verticalCenter: parent.verticalCenter; text: count }
            }
        }
    }

    // Changed files as the Explorer's tree: folders from their paths, a folder with a single
    // subfolder and no files compacted into "src / agent / qml", files under their folder.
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
                rows.push({ folder: true, name: label, depth: depth, key: section + key, open: open })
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
            FaifoFileRow {
                required property var modelData
                width: parent.width
                text: modelData.name
                folder: modelData.folder
                depth: modelData.depth
                // As the app's explorer: a file keeps the folder's chevron slot free, so its icon
                // and name line up with the folders beside it.
                leftPadding: indent + (folder ? 0 : recipe.chevronSize + recipe.folderSpacing)
                status: modelData.folder ? "" : modelData.status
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

                IndentGuides { anchors.fill: parent; depth: parent.depth }
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            visible: screen.listShown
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

                Column {
                    Layout.fillWidth: true
                    Layout.margins: screen.px(14)
                    Row {
                        spacing: screen.px(8)
                        FaifoIcon { name: "folder-open"; box: screen.px(14); color: FaifoTheme.t.textSecondary; anchors.verticalCenter: parent.verticalCenter }
                        Text { text: screen.window.repository; color: FaifoTheme.t.textMain; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(14); font.weight: Font.Medium }
                    }
                    Text { leftPadding: screen.px(22); width: parent.width; elide: Text.ElideMiddle; text: screen.branch; color: FaifoTheme.t.textMuted; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(13) }
                }

                // The changes scroll between the repository and the terminal hint.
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
                        Section { id: changes; title: "Changes"; count: screen.changedFiles.length }
                        ChangeTree { visible: changes.open; files: screen.changedFiles; section: "changes" }
                        Section { id: staged; visible: count > 0 || !screen.review; title: "Staged Changes"; count: screen.stagedFiles.length }
                        ChangeTree { visible: staged.open && staged.visible; files: screen.stagedFiles; section: "staged" }
                    }
                }

                Column {
                    Layout.fillWidth: true
                    Layout.margins: screen.px(14)
                    spacing: screen.px(10)
                    Text { text: "Run Git commands in the terminal"; color: FaifoTheme.t.textMuted; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(12) }
                    FaifoButton { text: "Open terminal"; iconName: "terminal"; onClicked: screen.window.notify("Terminal opened in " + screen.branch) }
                }
            }

            Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: FaifoTheme.t.panelBorder }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            FaifoSelect {
                objectName: "changedFileSelect"
                visible: !screen.listShown && !screen.unchanged
                Layout.fillWidth: true
                Layout.margins: screen.px(10)
                Accessible.name: "Changed file"
                model: screen.allFiles.map(file => (file.path ? file.path + "/" : "") + file.name)
                currentIndex: screen.allFiles.indexOf(screen.selectedFile)
                onActivated: index => screen.selected = screen.allFiles[index].name
            }

            RowLayout {
                visible: !screen.unchanged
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
                visible: !screen.unchanged
                Layout.fillWidth: true
                path: screen.selectedFile ? screen.selectedFile.path.split("/") : []
                FaifoSegmentedControl {
                    options: ["Inline", "Side by side"]
                    currentIndex: screen.mode
                    onActivated: index => screen.mode = index
                }
            }

            // A new worktree has nothing to show until someone edits in it.
            FaifoEmptyState {
                objectName: "gitEmpty"
                visible: screen.unchanged
                Layout.fillWidth: true
                Layout.fillHeight: true
                iconName: "compare"
                title: screen.worktreeGone ? "This worktree was cleaned up" : "No changes yet"
                message: screen.worktreeGone ? "The branch " + screen.branch + " stays. Create a worktree to go on." : "Edits in " + screen.branch + " show up here, ready to review. They do not wait for a setup."
                FixtureMenu {
                    objectName: "gitMockEvents"
                    visible: !screen.worktreeGone
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: screen.px(16)
                    events: [{ text: "Files are edited", run: () => screen.window.navigator.editFiles(screen.window.repository, screen.branch) }]
                }
            }

            Loader {
                id: reviewLoader
                active: !!screen.reviewSet && !screen.unchanged
                visible: active
                Layout.fillWidth: true
                Layout.fillHeight: true
                sourceComponent: DiffReviewPane {
                    window: screen.window
                    review: screen.review
                    worktree: screen.reviewKey
                    path: screen.selectedFile ? screen.review.pathOf(screen.selectedFile) : ""
                    onFileRequested: path => screen.selected = path.split("/").pop()
                    onOpenRequested: screen.window.openFile(screen.selected)
                }
            }

            Basic.ScrollView {
                id: scroll
                visible: !reviewLoader.active && !screen.unchanged
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: availableWidth

                Column {
                    width: scroll.availableWidth
                    Item {
                        width: parent.width
                        height: screen.px(46)
                        Text { x: screen.px(20); anchors.verticalCenter: parent.verticalCenter; text: "Working tree · " + screen.branch; color: FaifoTheme.t.textSecondary; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(13) }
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
