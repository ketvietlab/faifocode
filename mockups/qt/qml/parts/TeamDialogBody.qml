// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo

// A dialog's fields: they scroll when the window is too low for all of them, and the
// dialog's actions stay in view. The field that takes the keyboard focus scrolls into view
// with its label and its error.
Flickable {
    id: dialogBody
    default property alias fields: bodyFields.data
    property alias spacing: bodyFields.spacing
    readonly property real zoom: FaifoTheme.zoom
    readonly property bool scrolls: contentHeight > height + 1
    readonly property Item focused: Window.activeFocusItem
    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    Layout.fillWidth: true
    Layout.fillHeight: true
    // The scroll bar runs in the dialog's own margin, so the fields keep their width and place
    // when an error makes the form long enough to scroll.
    readonly property real gutter: px(16)
    Layout.rightMargin: -gutter
    implicitHeight: bodyFields.height
    contentHeight: bodyFields.height
    property bool followEnd: false
    function positionAtEnd() { if (followEnd) contentY = Math.max(0, contentHeight - height) }
    function scrollToEnd() { followEnd = true; positionAtEnd() }
    // The field row around an item, with its label and its help or error, or a TeamCheck with its
    // description; the item itself when it has no row, or a row too tall to show whole.
    function rowOf(item) {
        for (let row = item.parent; row && row !== bodyFields; row = row.parent)
            if ((row.label !== undefined && row.error !== undefined) || row.boxName !== undefined)
                return row.height <= height ? row : item
        return item
    }
    function reveal(item) {
        if (!scrolls || !item || item.height > height)
            return
        let parent = item
        while (parent && parent !== bodyFields)
            parent = parent.parent
        if (!parent)
            return
        const row = rowOf(item)
        const top = row.mapToItem(bodyFields, 0, 0).y
        const spare = height - row.height
        const above = Math.min(px(12), spare / 2)
        // Below a control without a row there is its help or its error, up to two lines.
        const below = Math.min(row === item ? px(48) : px(12), spare - above)
        if (top - above < contentY)
            contentY = Math.max(0, top - above)
        else if (top + row.height + below > contentY + height)
            contentY = Math.min(contentHeight - height, top + row.height + below - height)
        else
            return
        followEnd = false
    }
    // An error can appear, or fields above can grow, while the focus stays: the focused row is
    // kept in view until the user scrolls away from it.
    property bool followFocus: false
    readonly property Item focusedRow: focused ? rowOf(focused) : null
    function revealFocused() { if (followFocus) reveal(focused) }
    function settle() { if (followEnd) positionAtEnd(); else revealFocused() }
    onFocusedChanged: { followFocus = true; Qt.callLater(revealFocused) }
    onHeightChanged: Qt.callLater(settle)
    onContentHeightChanged: Qt.callLater(settle)
    onMovementStarted: { followEnd = false; followFocus = false }
    Connections {
        target: dialogBody.focusedRow
        function onHeightChanged() { Qt.callLater(dialogBody.settle) }
    }
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    Basic.ScrollBar.vertical: Basic.ScrollBar {
        policy: dialogBody.scrolls ? Basic.ScrollBar.AlwaysOn : Basic.ScrollBar.AlwaysOff
        onPressedChanged: if (pressed) { dialogBody.followEnd = false; dialogBody.followFocus = false }
    }
    Column {
        id: bodyFields
        width: dialogBody.width - dialogBody.gutter
        spacing: dialogBody.px(14)
    }
}
