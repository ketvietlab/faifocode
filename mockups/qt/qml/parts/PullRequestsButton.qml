// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

FaifoIconButton {
    id: button

    required property bool hasOpenPullRequests

    iconName: "pull-request"
    text: "Pull requests"
    Accessible.description: hasOpenPullRequests ? "Has open pull requests" : ""

    Rectangle {
        objectName: button.objectName + "Dot"
        visible: button.hasOpenPullRequests
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: FaifoTheme.px(3, FaifoTheme.zoom)
        width: FaifoTheme.px(6, FaifoTheme.zoom)
        height: width
        radius: width / 2
        color: FaifoTheme.t.accentText
        Accessible.ignored: true
    }
}
