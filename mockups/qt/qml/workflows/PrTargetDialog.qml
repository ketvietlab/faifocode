// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo

// A pull request that serves more than one task: the user says which conversation it belongs to.
// It opens over the team's page and only sets where Attention shows the pull request.
FaifoDialog {
    id: dialog
    objectName: "prTargetDialog"
    required property var window
    readonly property var pulls: window.flows.pulls
    property int number: 0
    property string chosen: ""
    // What to open once the user chose, or null for the conversation alone.
    property var next: null
    readonly property var request: number ? pulls.of(number) : null
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    function ask(requestNumber, then) { number = requestNumber; next = then || null; chosen = ""; open() }

    title: "Which conversation is #" + number + " for?"
    FlowText {
        Layout.fillWidth: true
        size: 14
        text: dialog.request ? "“" + dialog.request.title + "” is linked to " + dialog.request.tasks.length
                               + " tasks. Attention shows it with the conversation you choose. The team's work does not change." : ""
    }
    Column {
        Layout.fillWidth: true
        Layout.topMargin: dialog.px(14)
        spacing: dialog.px(6)
        Repeater {
            model: dialog.request ? dialog.request.tasks : []
            FaifoChoice {
                required property var modelData
                objectName: "prTarget" + modelData.owner
                width: parent.width
                kind: FaifoTheme.ToggleKind.Radio
                checkable: true
                checked: dialog.chosen === modelData.owner
                text: modelData.task + " · " + modelData.title
                description: "@agent/" + modelData.owner
                onClicked: { dialog.chosen = modelData.owner; checked = Qt.binding(() => dialog.chosen === modelData.owner) }
            }
        }
    }
    actions: [
        FaifoButton { text: "Cancel"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: dialog.reject() },
        FaifoButton {
            objectName: "prTargetOpen"
            text: "Open conversation"
            variant: FaifoTheme.ButtonVariant.Primary
            enabled: dialog.chosen !== ""
            onClicked: {
                const repo = dialog.request.repo
                dialog.pulls.choose(dialog.number, dialog.chosen)
                dialog.accept()
                dialog.window.navigator.openAgent(dialog.chosen, repo)
                if (dialog.next) dialog.next()
            }
        }
    ]
}
