// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// A small "i" beside a label. Its tooltip shows on hover and on keyboard focus, and a screen
// reader gets the same words as the button's description. `text` names the button.
FaifoIconButton {
    id: button
    property string info
    controlSize: FaifoTheme.ControlSize.Small
    implicitWidth: FaifoTheme.px(20, FaifoTheme.zoom)
    implicitHeight: implicitWidth
    glyphSize: FaifoTheme.px(14, FaifoTheme.zoom)
    iconName: "info"
    showToolTip: false
    Accessible.description: info
    FaifoToolTip {
        visible: button.visible && (button.hovered || button.visualFocus)
        text: button.info
    }
}
