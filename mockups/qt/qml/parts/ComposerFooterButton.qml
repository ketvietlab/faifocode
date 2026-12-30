// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo

// A borderless control in the row below the composer card, as FaifoCode desktop draws its
// mode, branch and model buttons: an optional leading icon, the label and a chevron. `warning`
// colours an elevated choice such as Full access; `open` keeps the hover fill while its
// menu or dialog shows.
Basic.AbstractButton {
    id: control

    property string iconName
    property bool warning: false
    property bool open: false
    property bool active: false // something is set, such as a schedule
    property bool showLabel: true
    property bool showChevron: true // off where there is nothing to choose
    property bool interactive: true // off for a label that only explains itself in its tooltip
    property real maximumLabel: Infinity // a longer label elides in the middle
    readonly property color tint: warning ? FaifoTheme.t.warning : active ? FaifoTheme.t.accentHover : FaifoTheme.t.textSecondary

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    implicitHeight: px(28)
    // What the icons take. The label gets the rest and elides when a narrow row gives it less.
    readonly property real chrome: 2 * px(7) + (iconName !== "" ? px(14) + (showLabel ? px(6) : 0) : 0)
                                   + (showChevron ? px(14) + px(6) : 0)
    implicitWidth: chrome + (showLabel ? Math.min(label.implicitWidth, maximumLabel) : 0)
    hoverEnabled: true
    focusPolicy: interactive ? Qt.StrongFocus : Qt.NoFocus
    Accessible.name: text

    FaifoToolTip {
        visible: control.hovered && !control.open && control.Accessible.description !== ""
        text: control.Accessible.description
    }

    background: Rectangle {
        radius: control.px(6)
        color: control.interactive && (control.hovered || control.open || control.down) ? FaifoTheme.t.surfaceHover : "transparent"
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
                id: label
                anchors.verticalCenter: parent.verticalCenter
                visible: control.showLabel
                width: Math.min(implicitWidth, Math.max(0, control.width - control.chrome))
                elide: Text.ElideMiddle
                text: control.text
                color: control.tint
                font.family: FaifoTheme.fontFamily
                font.pixelSize: control.px(13)
            }
            FaifoIcon {
                anchors.verticalCenter: parent.verticalCenter
                visible: control.showChevron
                name: "chevron-down"
                weight: FaifoTheme.IconWeight.Regular
                box: control.px(14)
                rotation: control.open ? 180 : 0
                color: control.warning ? FaifoTheme.t.warning : FaifoTheme.t.textMuted
            }
        }
    }
}
