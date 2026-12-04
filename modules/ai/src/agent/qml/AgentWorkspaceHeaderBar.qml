import Faifo
import QtQuick

// The conversation header across the window, for the Editor and Git views
// (AgentWorkspaceView::createHeaderBar): the same header as above the transcript in Chat.
Rectangle {
    objectName: "agentWorkspaceHeaderBar"
    implicitHeight: header.implicitHeight
    color: FaifoTheme.t.pageBg

    AgentWorkspaceHeader {
        id: header
        anchors.fill: parent
        workspace: null
        // Only as tall as the header: its menus and tooltips need windows of their own.
        windowPopups: true
    }
}
