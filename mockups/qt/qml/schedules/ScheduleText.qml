// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// Product copy using the same text tokens and density as the Teams mock.
Text {
    color: FaifoTheme.t.textMain
    font.family: FaifoTheme.fontFamily
    font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
    textFormat: Text.PlainText
    wrapMode: Text.Wrap
    Accessible.name: text
    Accessible.role: Accessible.StaticText
}
