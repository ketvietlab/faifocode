// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import FaifoCodeMock

// The worktrees of every repository: their size, pull request and last use, and why each one
// stays. Those that nothing needs can be selected and removed together.
ColumnLayout {
    id: screen
    required property var window
    readonly property var resources: window.flows.resources
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    function openPreview() { if (resources.openPreview()) cleanup.open() }
    function closeDialogs() { cleanup.close() }
    function showState(state) {
        if (["preview", "results"].includes(state)) cleanup.open()
    }
    objectName: "worktreesScreen"
    spacing: 0

    Basic.ScrollView {
        id: scroll
        Layout.fillWidth: true
        Layout.fillHeight: true
        contentWidth: availableWidth
        // Without this an invisible bar takes the clicks on the last row.
        Basic.ScrollBar.horizontal.policy: Basic.ScrollBar.AlwaysOff
        clip: true

        Column {
            id: page
            x: Math.max(screen.px(24), (scroll.availableWidth - width) / 2)
            width: Math.min(scroll.availableWidth - screen.px(48), screen.px(960))
            topPadding: screen.px(28)
            bottomPadding: screen.px(28)
            spacing: screen.px(16)

            PageHeading {
                width: parent.width
                title: "Worktrees"
                description: screen.resources.worktrees.length + " worktrees use " + screen.resources.totalGb.toFixed(1) + " GB. "
                             + screen.resources.cleanGb.toFixed(1) + " GB of it can go."
            }
            Flow {
                width: parent.width
                spacing: screen.px(8)
                FaifoSegmentedControl {
                    objectName: "worktreeShow"
                    Accessible.name: "Show"
                    readonly property var ids: ["", "clean", "kept"]
                    options: ["All", "Can go", "Kept"]
                    currentIndex: ids.indexOf(screen.resources.show)
                    onActivated: index => screen.resources.show = ids[index]
                }
                FaifoSelect {
                    objectName: "worktreeRepository"
                    width: screen.px(180)
                    Accessible.name: "Repository"
                    readonly property var names: [""].concat(Array.from(new Set(screen.resources.worktrees.map(w => w.repo))))
                    model: names.map(n => n || "All repositories")
                    currentIndex: names.indexOf(screen.resources.repo)
                    onActivated: index => screen.resources.repo = names[index]
                }
                FaifoSelect {
                    objectName: "worktreeMachine"
                    width: screen.px(200)
                    Accessible.name: "Machine"
                    readonly property var names: ["", "This Mac", "Linux · cinder-build"]
                    model: names.map(n => n || "All machines")
                    currentIndex: names.indexOf(screen.resources.machine)
                    onActivated: index => screen.resources.machine = names[index]
                }
                FaifoButton {
                    objectName: "worktreeSelectAll"
                    text: "Select all that can go"
                    variant: FaifoTheme.ButtonVariant.Ghost
                    enabled: screen.resources.rows.some(w => screen.resources.reasonFor(w) === "" && !screen.resources.selected[w.id])
                    onClicked: screen.resources.selectAll()
                }
                FixtureMenu {
                    events: [{ text: "@agent/" + screen.window.flows.rewind.conversation + " ends its turn", enabled: screen.window.flows.rewind.busy,
                               run: () => screen.window.flows.rewind.stopTurn() }]
                }
            }
            FaifoEmptyState {
                width: parent.width
                visible: screen.resources.rows.length === 0
                iconName: "folder"
                title: "No worktree matches"
                message: "Choose another repository, machine or view."
            }
            Rectangle {
                visible: screen.resources.rows.length > 0
                width: parent.width
                height: list.height + 2
                radius: screen.px(8)
                color: FaifoTheme.t.panelBg
                border.color: FaifoTheme.t.panelBorder
                Column {
                    id: list
                    x: 1
                    y: 1
                    width: parent.width - 2
                    Repeater {
                        model: screen.resources.rows
                        WorktreeRow {
                            required property var modelData
                            required property int index
                            width: list.width
                            worktree: modelData
                            divider: index > 0
                            reason: screen.resources.reasonFor(modelData)
                            cleanReason: screen.resources.whyClean(modelData)
                            selected: !!screen.resources.selected[modelData.id]
                            onToggled: screen.resources.toggle(modelData.id)
                            onAgentRequested: screen.window.navigator.openAgent(modelData.agent, modelData.repo)
                        }
                    }
                }
            }
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: actions.height + screen.px(20)
        visible: screen.resources.chosen.length > 0
        color: FaifoTheme.t.panelBgSubtle
        Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
        FlowText {
            objectName: "worktreeSelection"
            x: page.x
            anchors.verticalCenter: parent.verticalCenter
            width: actions.x - x - screen.px(12)
            text: screen.resources.chosen.length + " selected · " + screen.resources.chosenGb.toFixed(1) + " GB"
        }
        Row {
            id: actions
            x: page.x + page.width - width
            anchors.verticalCenter: parent.verticalCenter
            spacing: screen.px(8)
            FaifoButton { text: "Clear"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: screen.resources.clearSelection() }
            FaifoButton { objectName: "worktreePreview"; text: "Preview cleanup"; variant: FaifoTheme.ButtonVariant.Primary; onClicked: screen.openPreview() }
        }
    }
    WorktreeCleanupDialog { id: cleanup; resources: screen.resources }
}
