// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// A page's heading (`.page-heading`): an optional eyebrow, the title, a description and
// right-aligned actions.
Item {
    id: heading

    property string eyebrow
    property string title
    property string description
    property bool wrapTitle: false
    property bool stackActions: false
    default property alias actions: actionRow.data

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    implicitHeight: Math.max(texts.implicitHeight, actionRow.y + actionRow.height)

    Column {
        id: texts
        width: heading.stackActions ? parent.width : parent.width - actionRow.width - heading.px(16)
        spacing: heading.px(8)
        Text {
            visible: heading.eyebrow !== ""
            text: heading.eyebrow
            color: FaifoTheme.t.accentText
            font.family: FaifoTheme.fontFamily
            font.pixelSize: heading.px(12)
            font.weight: Font.Medium
            font.letterSpacing: heading.px(1.6)
        }
        Text {
            width: heading.wrapTitle ? parent.width : implicitWidth
            wrapMode: heading.wrapTitle ? Text.Wrap : Text.NoWrap
            text: heading.title
            color: FaifoTheme.t.textMain
            font.family: FaifoTheme.fontFamily
            font.pixelSize: heading.px(30)
            font.weight: Font.DemiBold
        }
        Text {
            width: parent.width
            visible: text !== ""
            wrapMode: Text.Wrap
            text: heading.description
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: heading.px(14)
        }
    }

    Row {
        id: actionRow
        anchors.right: parent.right
        y: heading.stackActions ? texts.height + heading.px(8) : heading.px(12)
        spacing: heading.px(8)
    }
}
