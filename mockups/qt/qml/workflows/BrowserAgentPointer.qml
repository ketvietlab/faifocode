// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Shapes
import Faifo

// The agent's own pointer. It must never pass for the user's: the system draws that one, and it is
// the only arrow with a tail. This one is a dart in the accent colour with the agent's name on it,
// and a ring where it presses. A light edge keeps it visible on any page.
Item {
    id: pointer
    property point target
    property string action: ""
    property string agentName: ""
    readonly property var actions: ({ click: "Click", type: "Type", press: "Press a key", hover: "Hover", select: "Select", scroll: "Scroll", navigate: "Open" })
    readonly property real u: px(28) / 24
    readonly property color edge: "#ffffff"
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }

    x: target.x
    y: target.y
    Behavior on x { enabled: pointer.visible; NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
    Behavior on y { enabled: pointer.visible; NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
    onTargetChanged: if (visible && ["click", "press", "select"].includes(action)) press.restart()

    Rectangle {
        id: ring
        width: pointer.px(36)
        height: width
        radius: width / 2
        x: -width / 2
        y: -height / 2
        color: "transparent"
        border.width: pointer.px(2)
        border.color: FaifoTheme.t.accent
        opacity: 0
        ParallelAnimation {
            id: press
            NumberAnimation { target: ring; property: "scale"; from: 0.3; to: 1; duration: 420; easing.type: Easing.OutCubic }
            NumberAnimation { target: ring; property: "opacity"; from: 0.9; to: 0; duration: 420; easing.type: Easing.InQuad }
        }
    }
    // The tip is at the point itself.
    Shape {
        width: pointer.px(28)
        height: pointer.px(28)
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            fillColor: FaifoTheme.t.accent
            strokeColor: pointer.edge
            strokeWidth: 2 * pointer.u
            joinStyle: ShapePath.RoundJoin
            startX: 0; startY: 0
            PathLine { x: 7.2 * pointer.u; y: 20 * pointer.u }
            PathLine { x: 10.8 * pointer.u; y: 10.8 * pointer.u }
            PathLine { x: 20 * pointer.u; y: 7.2 * pointer.u }
            PathLine { x: 0; y: 0 }
        }
    }
    Rectangle {
        objectName: "browserAction"
        // Beside the dart, on the side that has room.
        readonly property bool before: pointer.target.x + pointer.px(18) + width > pointer.parent.width
        readonly property bool above: pointer.target.y + pointer.px(21) + height > pointer.parent.height
        x: before ? -width - pointer.px(4) : pointer.px(18)
        y: above ? -height - pointer.px(4) : pointer.px(21)
        width: label.implicitWidth + pointer.px(16)
        height: label.implicitHeight + pointer.px(6)
        radius: height / 2
        color: FaifoTheme.t.accent
        border.color: pointer.edge
        Text {
            id: label
            anchors.centerIn: parent
            text: [pointer.agentName, pointer.actions[pointer.action]].filter(Boolean).join(" · ")
            textFormat: Text.PlainText
            color: pointer.edge
            font.family: FaifoTheme.fontFamily
            font.pixelSize: pointer.px(12)
            font.weight: Font.Medium
        }
    }
}
