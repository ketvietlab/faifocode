// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// size is the wordmark's pixel size, including the caller's zoom.
Item {
    id: lockup
    property string edition: "lite"
    property real size: 17
    property bool dark: FaifoTheme.dark
    property color textColor: FaifoTheme.t.textMain
    // "Plus", the Pro frame and its text are the interface's accent: the kit's accent-text
    // token. A specimen drawn in the other theme (the Brand screen) uses that theme's value of
    // the same token, which FaifoTheme does not expose for the theme it is not in.
    readonly property color brandColor: dark === FaifoTheme.dark ? FaifoTheme.t.accentText
                                        : dark ? "#9EB5FF" : "#1238DB"
    readonly property real markSize: size * 1.45
    implicitWidth: markSize + markSize * 0.12 + word.implicitWidth
                   + (edition === "pro" ? size * 0.3 + badge.width : 0)
    implicitHeight: Math.max(markSize, word.implicitHeight, badge.height)
    FontMetrics { id: wordMetrics; font: word.font }
    Image {
        width: lockup.markSize; height: width
        anchors.verticalCenter: parent.verticalCenter
        source: "qrc:/qt/qml/KetPlusMock/assets/ketplus-mark-v2.png"
        sourceSize: Qt.size(width * 2, height * 2)
    }
    Text {
        id: word
        x: lockup.markSize * 1.12
        anchors.verticalCenter: parent.verticalCenter
        textFormat: Text.StyledText
        text: "ket<font color='" + lockup.brandColor + "'>Plus</font>"
        color: lockup.textColor
        font.family: "KET Sans"
        font.weight: Font.Bold
        font.pixelSize: lockup.size
        font.letterSpacing: -lockup.size * 0.015
    }
    Rectangle {
        id: badge
        visible: lockup.edition === "pro"
        x: word.x + word.implicitWidth + lockup.size * 0.3
        y: word.y + word.baselineOffset - wordMetrics.tightBoundingRect("x").height / 2 - height / 2
        width: label.implicitWidth + label.font.pixelSize * 0.7
        height: label.implicitHeight + label.font.pixelSize * 0.24
        radius: height * 0.25
        color: "transparent"
        border.color: lockup.brandColor
        border.width: 1.5 * FaifoTheme.zoom
        border.pixelAligned: false
        antialiasing: true
        Text {
            id: label
            anchors.centerIn: parent
            text: "Pro"
            font.family: "KET Sans"
            font.weight: Font.Bold
            font.pixelSize: lockup.size * 0.6
            color: lockup.brandColor
        }
    }
}
