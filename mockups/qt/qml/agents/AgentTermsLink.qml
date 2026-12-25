// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// A vendor's terms page: its name, nothing about what it says.
FaifoButton {
    required property var link
    required property var window

    text: link.label
    iconName: "arrow-up-right"
    variant: FaifoTheme.ButtonVariant.Ghost
    controlSize: FaifoTheme.ControlSize.Small
    Accessible.description: "Opens " + link.url + " in your browser"
    onClicked: window.notify("Opens " + link.url)
}
