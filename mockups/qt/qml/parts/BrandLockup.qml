// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import "BrandData.js" as Brand

// size is the wordmark's pixel size, including the caller's zoom. The name, its parts, the type
// and the proportions come from BrandData.js, which the Brand screen lists.
Item {
    id: lockup
    property string edition: "lite"
    property real size: 17
    property bool dark: FaifoTheme.dark
    property color textColor: FaifoTheme.t.textMain
    // The second part of the name, the Pro frame and its text are the interface's accent: the kit's accent-text
    // token. A specimen drawn in the other theme (the Brand screen) uses that theme's value of
    // the same token, which FaifoTheme does not expose for the theme it is not in.
    readonly property color brandColor: dark === FaifoTheme.dark ? FaifoTheme.t.accentText
                                        : dark ? "#9EB5FF" : "#1238DB"
    readonly property real markSize: size * Brand.wordmark.markScale
    implicitWidth: markSize * (1 + Brand.wordmark.markGap) + word.implicitWidth
                   + (edition === "pro" ? size * Brand.wordmark.badge.gap + badge.width : 0)
    implicitHeight: Math.max(markSize, word.implicitHeight, badge.height)
    FontMetrics { id: wordMetrics; font: word.font }
    Image {
        width: lockup.markSize; height: width
        anchors.verticalCenter: parent.verticalCenter
        source: Brand.markSource
        sourceSize: Qt.size(width * 2, height * 2)
    }
    Text {
        id: word
        x: lockup.markSize * (1 + Brand.wordmark.markGap)
        anchors.verticalCenter: parent.verticalCenter
        textFormat: Text.StyledText
        text: Brand.wordmark.parts[0] + "<font color='" + lockup.brandColor + "'>"
              + Brand.wordmark.parts[1] + "</font>"
        color: lockup.textColor
        font.family: Brand.wordmark.font
        font.weight: Brand.wordmark.weight
        font.pixelSize: lockup.size
        font.letterSpacing: lockup.size * Brand.wordmark.letterSpacing
    }
    Rectangle {
        id: badge
        visible: lockup.edition === "pro"
        x: word.x + word.implicitWidth + lockup.size * Brand.wordmark.badge.gap
        y: word.y + word.baselineOffset - wordMetrics.tightBoundingRect("x").height / 2 - height / 2
        width: label.implicitWidth + label.font.pixelSize * 0.7
        height: label.implicitHeight + label.font.pixelSize * 0.24
        radius: height * Brand.wordmark.badge.radius
        color: "transparent"
        border.color: lockup.brandColor
        border.width: Brand.wordmark.badge.border * FaifoTheme.zoom
        border.pixelAligned: false
        antialiasing: true
        Text {
            id: label
            anchors.centerIn: parent
            text: Brand.wordmark.badge.text
            font.family: Brand.wordmark.font
            font.weight: Brand.wordmark.weight
            font.pixelSize: lockup.size * Brand.wordmark.badge.textScale
            color: lockup.brandColor
        }
    }
}
