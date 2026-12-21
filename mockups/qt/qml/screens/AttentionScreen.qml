// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import FaifoCodeMock

// What waits for the user in every repository and on every machine, by what they have to do.
// A row opens the fact itself; only an answer or a retry there closes it.
Basic.ScrollView {
    id: screen
    required property var window
    readonly property var attention: window.flows.attention
    readonly property var offlineMachines: Object.keys(attention.offline)
    readonly property var shown: attention.groups.filter(g => !attention.group || g.id === attention.group)
    readonly property int total: attention.matching(attention.repo, attention.machine).length
    readonly property int visibleCount: shown.reduce((sum, g) => sum + attention.inGroup(g.id).length, 0)
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }

    objectName: "attentionScreen"
    contentWidth: availableWidth
    // Without this an invisible bar takes the clicks on the last row.
    Basic.ScrollBar.horizontal.policy: Basic.ScrollBar.AlwaysOff
    clip: true

    Column {
        id: page
        x: Math.max(screen.px(24), (screen.availableWidth - width) / 2)
        width: Math.min(screen.availableWidth - screen.px(48), screen.px(880))
        topPadding: screen.px(28)
        bottomPadding: screen.px(28)
        spacing: screen.px(16)

        PageHeading {
            width: parent.width
            title: "Attention"
            description: "Questions, failures and finished work that wait for you. Opening one does not answer it."
            stackActions: width < screen.px(560)
            FixtureMenu {
                readonly property var next: screen.window.flows.pulls.nextEvent
                events: [
                    { text: next ? next.text : "No more pull request events", enabled: !!next, run: () => screen.window.flows.pulls.step() },
                    { text: "cinder-build goes offline", enabled: !screen.offlineMachines.length,
                      run: () => screen.attention.disconnect("Linux · cinder-build", "14:02") },
                    { text: "cinder-build reconnects", enabled: screen.offlineMachines.length > 0,
                      run: () => screen.attention.reconnect("Linux · cinder-build") }
                ]
            }
        }

        Flow {
            width: parent.width
            spacing: screen.px(8)
            FaifoSegmentedControl {
                objectName: "attentionGroup"
                Accessible.name: "Show"
                options: ["All"].concat(screen.attention.groups.map(g => g.title))
                currentIndex: screen.attention.groups.findIndex(g => g.id === screen.attention.group) + 1
                onActivated: index => screen.attention.group = index ? screen.attention.groups[index - 1].id : ""
            }
            FaifoSelect {
                objectName: "attentionRepository"
                width: screen.px(180)
                Accessible.name: "Repository"
                readonly property var names: ["", "cinder-trail", "cinder-trail-lab"]
                model: names.map(n => n || "All repositories")
                currentIndex: names.indexOf(screen.attention.repo)
                onActivated: index => screen.attention.repo = names[index]
            }
            FaifoSelect {
                objectName: "attentionMachine"
                width: screen.px(200)
                Accessible.name: "Machine"
                readonly property var names: ["", "This Mac", "Linux · cinder-build"]
                model: names.map(n => n || "All machines")
                currentIndex: names.indexOf(screen.attention.machine)
                onActivated: index => screen.attention.machine = names[index]
            }
        }

        Repeater {
            model: screen.offlineMachines
            FaifoBanner {
                required property var modelData
                objectName: "attentionOffline"
                width: page.width
                tone: FaifoTheme.BannerTone.Warning
                title: modelData + " is offline"
                message: "Its entries are from " + screen.attention.offline[modelData] + " and may have changed. You can read them. Answers work again once it reconnects."
                actionText: "Reconnect"
                actionIcon: "refresh"
                onActionTriggered: {
                    screen.attention.reconnect(modelData)
                    screen.window.notify("Reconnected to " + modelData)
                }
            }
        }

        FaifoEmptyState {
            objectName: "attentionEmpty"
            width: parent.width
            visible: screen.visibleCount === 0
            iconName: "check"
            title: screen.attention.entries.length ? "Nothing here with these filters" : "Nothing waits for you"
            message: screen.attention.entries.length ? "Other repositories, machines or groups still have entries."
                                                     : "Questions, failures and finished work will show up here."
            actionText: screen.attention.entries.length ? "Clear filters" : ""
            onActionTriggered: screen.attention.show("", "")
        }

        Repeater {
            model: screen.shown
            Column {
                id: section
                required property var modelData
                readonly property var rows: screen.attention.inGroup(modelData.id)
                width: page.width
                visible: rows.length > 0
                spacing: screen.px(6)
                Row {
                    spacing: screen.px(8)
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: section.modelData.title
                        color: FaifoTheme.t.textMain
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: screen.px(15)
                        font.weight: Font.DemiBold
                        Accessible.role: Accessible.Heading
                    }
                    FaifoBadge { anchors.verticalCenter: parent.verticalCenter; text: section.rows.length }
                }
                Rectangle {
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
                            model: section.rows
                            AttentionRow {
                                required property var modelData
                                required property int index
                                width: list.width
                                entry: modelData
                                divider: index > 0
                                offline: !!screen.attention.offline[modelData.machine]
                                onOpened: screen.window.navigator.openAttention(modelData.key)
                                onDismissed: screen.attention.resolve(modelData.key)
                            }
                        }
                    }
                }
            }
        }
    }
}
