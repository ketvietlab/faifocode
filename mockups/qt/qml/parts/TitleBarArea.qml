// SPDX-License-Identifier: MPL-2.0
import QtQuick
import FaifoCodeMock.Native

// Empty space that stands in for the title bar when the window has none (Mock.titleBand):
// dragging it moves the window, and a double-click does what a title bar's does (on macOS,
// the System Settings action: Zoom by default, which fills the screen without full screen).
// Controls above it keep their own clicks.
Item {
    id: area

    enabled: Mock.titleBand > 0

    DragHandler {
        target: null
        onActiveChanged: if (active) area.Window.window.startSystemMove()
    }

    TapHandler {
        onDoubleTapped: Mock.titleBarDoubleClicked(area.Window.window)
    }
}
