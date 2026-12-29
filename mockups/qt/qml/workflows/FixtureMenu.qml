// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// The mock's own control: it plays the events that an agent, a machine or GitHub would cause.
// `events` is a list of { text, run }. It is not part of the design.
FaifoButton {
    id: button
    property var events: []
    property bool compact: false
    text: compact ? "" : "Mock events"
    Accessible.name: "Mock events"
    iconName: "sliders"
    variant: FaifoTheme.ButtonVariant.Ghost
    controlSize: FaifoTheme.ControlSize.Small
    Accessible.description: "Plays a sample event. This menu is only in the mock."
    onClicked: menu.open()

    FaifoMenu {
        id: menu
        y: button.height
        Instantiator {
            model: button.events
            delegate: FaifoMenuItem {
                required property var modelData
                objectName: "mockEvent" + modelData.text.replace(/[^A-Za-z]/g, "")
                text: modelData.text
                enabled: modelData.enabled !== false
                // An event can change `events`, which replaces this item before the menu closes itself.
                onTriggered: { menu.close(); modelData.run() }
            }
            onObjectAdded: (index, object) => menu.insertItem(index, object)
            onObjectRemoved: (index, object) => menu.removeItem(object)
        }
    }
}
