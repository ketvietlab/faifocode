// SPDX-License-Identifier: MPL-2.0
import Faifo
import QtQuick

// FaifoCode lockup for the Agent Workspace sidebar.
// `size` is the wordmark's pixel size, including the caller's zoom.
Item {
    id: lockup
    property real size: 17
    property color textColor: FaifoTheme.t.textMain
    readonly property color brandColor: FaifoTheme.t.accentText
    readonly property real markSize: size * 1.45
    readonly property string productName: "FaifoCode"
    implicitWidth: markSize * 1.12 + word.implicitWidth
    implicitHeight: Math.max(markSize, word.implicitHeight)
    Accessible.role: Accessible.StaticText
    Accessible.name: productName

    Image {
        objectName: "brandLockupMark"
        width: lockup.markSize; height: width
        anchors.verticalCenter: parent.verticalCenter
        source: "qrc:/agent/icons/faifocode-mark-128.png"
        sourceSize: Qt.size(width * 2, height * 2)
        smooth: true
        mipmap: true
    }
    Text {
        id: word
        objectName: "brandLockupWordmark"
        x: lockup.markSize * 1.12
        anchors.verticalCenter: parent.verticalCenter
        textFormat: Text.StyledText
        text: "Faifo<font color='" + lockup.brandColor + "'>Code</font>"
        color: lockup.textColor
        font.family: "Porto Faifo Sans"
        font.weight: Font.Bold
        font.pixelSize: lockup.size
        font.letterSpacing: -lockup.size * 0.015
        Accessible.ignored: true
    }
}
