// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo

// The agent's browser calls in the transcript. The latest row has Show Browser, which brings the
// page that the agent uses to the front, also after the user closed its tab or hid the pane.
Column {
    id: activity
    required property var window
    property bool offered: false
    readonly property var browser: window.flows.browser
    readonly property var steps: browser.steps
    signal requested()
    spacing: FaifoTheme.px(14, FaifoTheme.zoom)

    FaifoActivityGroup {
        width: parent.width
        visible: activity.steps.length > 0
        text: activity.steps.length === 1 ? "Used browser" : "Used browser " + activity.steps.length + " times"
        expanded: true
        Repeater {
            model: activity.steps
            RowLayout {
                id: row
                required property var modelData
                required property int index
                width: parent ? parent.width : 0
                spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                TranscriptActivityItem {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    window: activity.window
                    step: row.modelData
                }
                FaifoButton {
                    objectName: "browserShow"
                    Layout.alignment: Qt.AlignTop
                    visible: row.index === activity.steps.length - 1 && activity.offered
                    text: "Show Browser"
                    variant: FaifoTheme.ButtonVariant.Ghost
                    controlSize: FaifoTheme.ControlSize.Small
                    onClicked: activity.requested()
                }
            }
        }
    }
    Row {
        visible: activity.browser.running
        spacing: FaifoTheme.px(8, FaifoTheme.zoom)
        FaifoActivityIndicator { anchors.verticalCenter: parent.verticalCenter }
        FlowText { text: "Working" }
    }
    FixtureMenu {
        objectName: "browserEvents"
        events: [
            { text: "The agent opens a page", enabled: activity.browser.running, run: () => activity.browser.open("trails") },
            { text: "The agent types", enabled: activity.browser.ready, run: () => activity.browser.type() },
            { text: "The agent clicks", enabled: activity.browser.ready, run: () => activity.browser.click() },
            { text: "The agent opens a second page", enabled: activity.browser.running && !activity.browser.isOpen("ridge"), run: () => activity.browser.open("ridge") },
            { text: "The agent asks for a website that is not allowed", enabled: activity.browser.running, run: () => activity.browser.open("tiles") },
            { text: "The agent closes the page", enabled: activity.browser.openPages.length > 0, run: () => activity.browser.close(activity.browser.agentPage) },
            { text: "The browser stops", enabled: activity.browser.openPages.length > 0, run: () => activity.browser.crash() },
            { text: "The turn ends", enabled: activity.browser.running, run: () => activity.browser.end() },
            { text: "The next turn starts", enabled: !activity.browser.running, run: () => activity.browser.nextTurn() }
        ]
    }
}
