// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo
import FaifoCodeMock

// The same picker on iPhone (FaifoCode App), shown in a 390 × 844 device frame for
// cross-platform review. The desktop sidebar is hidden on this screen.
Rectangle {
    id: screen

    required property var window
    property int repository: 0

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    color: FaifoTheme.t.pageBg

    FaifoButton {
        x: screen.px(20); y: screen.px(16)
        text: "Back to desktop"
        iconName: "arrow-left"
        variant: FaifoTheme.ButtonVariant.Ghost
        onClicked: screen.window.showScreen("workspace")
    }

    Rectangle {
        id: phone
        anchors.centerIn: parent
        width: screen.px(390) + screen.px(20)
        height: Math.min(parent.height - screen.px(40), screen.px(844) + screen.px(20))
        radius: screen.px(54)
        color: FaifoTheme.t.textMain
        Rectangle {
            anchors.fill: parent
            anchors.margins: screen.px(10)
            radius: screen.px(46)
            color: FaifoTheme.t.panelBgSubtle
            clip: true

            Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: screen.px(12); width: screen.px(120); height: screen.px(34); radius: height / 2; color: FaifoTheme.t.textMain }

            Text { x: screen.px(28); y: screen.px(70); text: "Review the startup flow"; color: FaifoTheme.t.textMain; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(17); font.weight: Font.DemiBold }
            Text { x: screen.px(28); y: screen.px(96); text: "@agent/9410 · Working"; color: FaifoTheme.t.textMuted; font.family: FaifoTheme.monoFontFamily; font.pixelSize: screen.px(14) }

            // The bottom sheet.
            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: parent.height * 0.72
                radius: screen.px(22)
                color: FaifoTheme.t.panelBg
                border.color: FaifoTheme.t.panelBorder
                Column {
                    x: screen.px(18); y: screen.px(10)
                    width: parent.width - 2 * x
                    spacing: screen.px(10)
                    Rectangle { anchors.horizontalCenter: parent.horizontalCenter; width: screen.px(36); height: screen.px(5); radius: height / 2; color: FaifoTheme.t.borderStrong }
                    Text { text: "Repository & worktree"; color: FaifoTheme.t.textMain; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(17); font.weight: Font.DemiBold }
                    FaifoTextField { width: parent.width; leadingIcon: "search"; placeholderText: "Search repositories or branches" }
                    Text { text: "REPOSITORIES"; color: FaifoTheme.t.textMuted; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(11); font.letterSpacing: 1 }
                    Repeater {
                        model: Fixtures.pickerRepositories.slice(0, 4)
                        FaifoTreeItem {
                            required property var modelData
                            required property int index
                            width: parent.width
                            text: modelData.name
                            iconName: "folder"
                            count: String(modelData.count)
                            checked: screen.repository === index
                            onClicked: screen.repository = index
                        }
                    }
                    Text { text: "WORKTREES"; color: FaifoTheme.t.textMuted; font.family: FaifoTheme.fontFamily; font.pixelSize: screen.px(11); font.letterSpacing: 1 }
                    Repeater {
                        model: Fixtures.pickerRepositories[screen.repository].worktrees
                        FaifoTreeItem {
                            required property var modelData
                            width: parent.width
                            text: modelData.branch
                            detail: modelData.path
                            iconName: "branch"
                        }
                    }
                    FaifoButton { width: parent.width; text: "Use for the next turn"; variant: FaifoTheme.ButtonVariant.Primary; onClicked: screen.window.notify("Applies from the next turn") }
                }
            }
        }
    }
}
