// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// Body text of the workflow surfaces: plain, wrapped, in the secondary colour.
Text {
    property real size: 13
    textFormat: Text.PlainText
    wrapMode: Text.Wrap
    color: FaifoTheme.t.textSecondary
    font.family: FaifoTheme.fontFamily
    font.pixelSize: FaifoTheme.px(size, FaifoTheme.zoom)
}
