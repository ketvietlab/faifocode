import Faifo
import QtQuick
import QtQuick.Controls.Basic as Basic

// A transcript copy button. After a click the icon turns into a check and the
// label into "Copied" for a moment, so the click visibly did something.
Basic.ToolButton {
    id: control

    // What the button copies, as its tool tip and accessible name.
    property string label: "Copy"
    property bool showToolTip: true
    property color idleColor: "transparent"
    property color hoverColor: FaifoTheme.t.surfaceHover
    property real cornerRadius: FaifoTheme.px(4, FaifoTheme.zoom)
    property bool focusBorder: false
    property int copiedInterval: 1500
    readonly property bool copied: copiedTimer.running

    focusPolicy: Qt.TabFocus
    contentItem: Item {
        implicitWidth: FaifoTheme.px(16, FaifoTheme.zoom)
        implicitHeight: implicitWidth
        FaifoIcon {
            anchors.centerIn: parent
            box: Math.min(parent.width, parent.height)
            name: FaifoTheme.iconForLucide(control.copied ? "check" : "copy")
            color: control.copied ? FaifoTheme.t.textMain : FaifoTheme.t.textMuted
        }
    }
    background: Rectangle {
        color: control.hovered ? control.hoverColor : control.idleColor
        border.color: control.focusBorder && control.visualFocus ? FaifoTheme.t.colorFocus : "transparent"
        radius: control.cornerRadius
    }
    // Runs alongside the instance's own onClicked, which does the copying.
    onClicked: copiedTimer.restart()
    Accessible.name: copied ? "Copied" : label

    Timer {
        id: copiedTimer
        interval: control.copiedInterval
    }
    FaifoToolTip {
        objectName: "ketToolTip"
        visible: control.showToolTip && (control.hovered || control.copied)
        text: control.copied ? "Copied" : control.label
    }
}
