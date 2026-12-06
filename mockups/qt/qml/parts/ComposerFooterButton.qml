// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo

// A borderless control in the row below the composer card, as FaifoCode desktop draws its
// mode and model buttons: an optional leading icon, the label and a chevron. `warning`
// colours an elevated choice such as Full access; `open` keeps the hover fill while its
// menu or dialog shows.
Basic.AbstractButton {
    id: control

    property string iconName
    property bool warning: false
    property bool open: false
    property bool showLabel: true
    readonly property color tint: warning ? FaifoTheme.t.warning : FaifoTheme.t.textSecondary

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    implicitHeight: px(28)
    implicitWidth: row.implicitWidth + 2 * px(7)
    hoverEnabled: true
    Accessible.name: text

    FaifoToolTip {
        visible: control.hovered && !control.open && control.Accessible.description !== ""
        text: control.Accessible.description
    }

    background: Rectangle {
        radius: control.px(6)
        color: control.hovered || control.open || control.down ? FaifoTheme.t.surfaceHover : "transparent"
        border.width: control.visualFocus ? 1 : 0
        border.color: FaifoTheme.t.accent
    }

    contentItem: Item {
        Row {
            id: row
            anchors.centerIn: parent
            spacing: control.px(6)

            FaifoIcon {
                anchors.verticalCenter: parent.verticalCenter
                visible: control.iconName !== ""
                name: control.iconName
                weight: FaifoTheme.IconWeight.Regular
                box: control.px(14)
                color: control.tint
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                visible: control.showLabel
                text: control.text
                color: control.tint
                font.family: FaifoTheme.fontFamily
                font.pixelSize: control.px(13)
            }
            FaifoIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: "chevron-down"
                weight: FaifoTheme.IconWeight.Regular
                box: control.px(14)
                rotation: control.open ? 180 : 0
                color: control.warning ? FaifoTheme.t.warning : FaifoTheme.t.textMuted
            }
        }
    }
}
