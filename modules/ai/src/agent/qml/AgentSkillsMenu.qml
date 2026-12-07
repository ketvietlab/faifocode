import Faifo
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo as Kit

Basic.Popup {
    id: skillsPopup
    required property var workspace
    required property var anchorItem
    readonly property var root: workspace
    objectName: "skillsPopup"
    focus: true
    y: -height - 4
    x: Math.min(0, root.width - anchorItem.mapToItem(root, 0, 0).x - width - 12)
    width: Math.min(FaifoTheme.px(420, FaifoTheme.zoom), root.width - FaifoTheme.px(24, FaifoTheme.zoom))
    height: Math.min(root.height - FaifoTheme.px(32, FaifoTheme.zoom), skillsContent.implicitHeight + FaifoTheme.px(16, FaifoTheme.zoom))
    padding: FaifoTheme.px(8, FaifoTheme.zoom)
    background: Rectangle {
        color: FaifoTheme.t.surfaceRaised
        radius: FaifoTheme.px(12, FaifoTheme.zoom)
        border.color: FaifoTheme.t.borderStrong
    }
    ColumnLayout {
        id: skillsContent
        width: parent.width
        spacing: FaifoTheme.px(6, FaifoTheme.zoom)
        RowLayout {
            Layout.fillWidth: true
            Text {
                Layout.fillWidth: true
                text: "Skills"
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: FaifoTheme.markdownRecipe(FaifoTheme.dark, FaifoTheme.zoom).bodyPixels
                font.weight: Font.DemiBold
            }
            Text {
                text: root.enabledSkillCount() + " enabled"
                color: FaifoTheme.t.textMuted
                font.family: FaifoTheme.fontFamily
                font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
            }
        }
        Text {
            Layout.fillWidth: true
            visible: agentHost.skills.length === 0
            text: "No SKILL.md files found in this project or user skills."
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
            wrapMode: Text.Wrap
        }
        ListView {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(root.height * 0.46, contentHeight)
            clip: true
            model: agentHost.skills
            delegate: Basic.ItemDelegate {
                id: skillOption
                required property var modelData
                width: ListView.view.width
                height: FaifoTheme.px(62, FaifoTheme.zoom)
                padding: FaifoTheme.px(8, FaifoTheme.zoom)
                contentItem: RowLayout {
                    spacing: FaifoTheme.px(10, FaifoTheme.zoom)
                    Rectangle {
                        Layout.preferredWidth: FaifoTheme.px(18, FaifoTheme.zoom)
                        Layout.preferredHeight: FaifoTheme.px(18, FaifoTheme.zoom)
                        radius: FaifoTheme.px(5, FaifoTheme.zoom)
                        color: modelData.enabled ? FaifoTheme.t.accent : "transparent"
                        border.width: 1
                        border.color: modelData.enabled ? FaifoTheme.t.accentHover : FaifoTheme.t.borderStrong
                        Text {
                            anchors.centerIn: parent
                            text: modelData.enabled ? "✓" : ""
                            color: FaifoTheme.t.actionPrimaryInk
                            font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                        }
                    }
                    Column {
                        Layout.fillWidth: true
                        spacing: FaifoTheme.px(3, FaifoTheme.zoom)
                        Text {
                            width: parent.width
                            text: modelData.name + " · " + modelData.source
                            color: FaifoTheme.t.textMain
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: FaifoTheme.markdownRecipe(FaifoTheme.dark, FaifoTheme.zoom).bodyPixels
                            font.weight: modelData.enabled ? Font.DemiBold : Font.Medium
                            elide: Text.ElideRight
                        }
                        Text {
                            width: parent.width
                            text: modelData.description || modelData.displayPath
                            color: FaifoTheme.t.textMuted
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                            elide: Text.ElideRight
                        }
                        Text {
                            width: parent.width
                            text: modelData.displayPath
                            color: FaifoTheme.t.textDisabled
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: FaifoTheme.dayDividerRecipe(FaifoTheme.dark, FaifoTheme.zoom).fontPixels
                            elide: Text.ElideMiddle
                        }
                    }
                }
                background: Rectangle {
                    radius: FaifoTheme.px(8, FaifoTheme.zoom)
                    color: modelData.enabled ? FaifoTheme.t.interactiveActive : parent.hovered ? FaifoTheme.t.surfaceHover : "transparent"
                }
                onClicked: agentHost.toggleSkill(modelData.path, !modelData.enabled)
                FaifoToolTip {
                    objectName: "ketToolTip"
                    visible: skillOption.hovered
                    text: modelData.description || modelData.displayPath
                }
            }
            ScrollBar.vertical: Basic.ScrollBar {
                policy: ScrollBar.AsNeeded
            }
        }
    }
}
