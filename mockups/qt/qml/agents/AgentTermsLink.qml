// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// The vendor's terms page: its name and address, nothing about what it says.
FaifoButton {
    required property var vendor
    required property var window

    text: vendor.vendor + " terms"
    iconName: "arrow-up-right"
    variant: FaifoTheme.ButtonVariant.Ghost
    controlSize: FaifoTheme.ControlSize.Small
    Accessible.description: "Opens " + vendor.terms + " in your browser"
    onClicked: window.notify("Opens " + vendor.terms)
}
