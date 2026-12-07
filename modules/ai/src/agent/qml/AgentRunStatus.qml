import QtQuick
import Faifo
import QtQuick.Layouts

Item {
    id: status
    required property var workspace
    objectName: "workingIndicator"
    implicitHeight: visible ? FaifoTheme.px(44, FaifoTheme.zoom) : 0
    Accessible.role: Accessible.StaticText
    Accessible.name: agentHost.runStatus || "Agent is working"
    readonly property bool animationAllowed: visible && agentHost.sessionRunning
        && agentHost.workingMotionEnabled && !agentHost.restoring
        && Window.window !== null && Window.window.visible
        && Window.window.visibility !== Window.Minimized

    RowLayout {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        spacing: FaifoTheme.px(9, FaifoTheme.zoom)

        FaifoActivityIndicator {
            id: workingIcon
            objectName: "workingAnimationIcon"
            Layout.preferredWidth: FaifoTheme.px(16, FaifoTheme.zoom)
            Layout.preferredHeight: FaifoTheme.px(16, FaifoTheme.zoom)
            running: status.animationAllowed
        }
        Text {
            objectName: "workingStatusLabel"
            Layout.fillWidth: true
            text: agentHost.runStatus || "Agent is working…"
            color: FaifoTheme.t.textSecondary
            elide: Text.ElideRight
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.activityRowRecipe(FaifoTheme.dark, FaifoTheme.zoom, false, true, false).fontPixels
        }
    }
}
