// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo

// A dialog's fields: they scroll when the window is too low for all of them, and the
// dialog's actions stay in view. The field that takes the keyboard focus scrolls into view.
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
    function reveal(item) {
        if (!scrolls || !item || item.height > height)
            return
        let parent = item
        while (parent && parent !== bodyFields)
            parent = parent.parent
        if (!parent)
            return
        const top = item.mapToItem(bodyFields, 0, 0).y
        const margin = px(12)
        // Below a field there is its help or its error, up to two lines.
        const below = Math.min(px(48), height - item.height)
        if (top - margin < contentY)
            contentY = Math.max(0, top - margin)
        else if (top + item.height + below > contentY + height)
            contentY = Math.min(contentHeight - height, top + item.height + below - height)
        else
            return
        followEnd = false
    }
    onFocusedChanged: Qt.callLater(() => dialogBody.reveal(dialogBody.focused))
    onHeightChanged: if (followEnd) Qt.callLater(positionAtEnd)
    onContentHeightChanged: if (followEnd) Qt.callLater(positionAtEnd)
    onMovementStarted: followEnd = false
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    Basic.ScrollBar.vertical: Basic.ScrollBar {
        policy: dialogBody.scrolls ? Basic.ScrollBar.AlwaysOn : Basic.ScrollBar.AlwaysOff
    }
    Column {
        id: bodyFields
        width: dialogBody.width - dialogBody.gutter
        spacing: dialogBody.px(14)
    }
}
