// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import FaifoCodeMock

Column {
    id: message
    required property var window
    readonly property var entry: window.scheduleStore.find(window.scheduledRunId)
    width: parent.width
    spacing: FaifoTheme.px(8, FaifoTheme.zoom)
    Item { width: 1; height: FaifoTheme.px(24, FaifoTheme.zoom) }
    FaifoButton {
        anchors.right: parent.right
        text: "Scheduled run: " + (message.entry ? message.entry.name : "Schedule") + " · 13/11 08:00"
        iconName: "clock"; variant: FaifoTheme.ButtonVariant.Ghost
        onClicked: message.window.openSchedules(message.entry ? message.entry.id : "")
    }
    FaifoUserMessage { width: parent.width; text: message.entry ? message.entry.prompt : "Run the scheduled task." }
    FaifoAssistantMessage {
        width: parent.width; name: "Leader · Codex"; time: "08:00"
        text: message.entry && message.entry.target === 2 ? "The morning release brief has started. I will check the overnight build and summarize the open release gates." : "The scheduled run has started. I will check the CI workflows and report the results in this conversation."
    }
}
