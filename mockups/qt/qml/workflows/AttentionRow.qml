// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo

// One entry of the inbox. The whole row opens the fact; a failure can also be dismissed here.
Basic.AbstractButton {
    id: row
    required property var entry
    property bool divider: false
    property bool offline: false
    readonly property bool failure: entry.group === "check"
    signal opened()
    signal dismissed()
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }

    objectName: "attention-" + entry.key
    implicitHeight: texts.implicitHeight + px(22)
    hoverEnabled: true
    text: entry.title
    Accessible.name: entry.title
    Accessible.description: entry.lines.concat([meta.text]).join(". ") + (entry.isNew ? ", unread" : "")
    onClicked: opened()

    background: Rectangle {
        color: row.hovered ? FaifoTheme.t.surfaceHover : "transparent"
        radius: row.px(7)
        border.width: row.visualFocus ? 2 : 0
        border.color: FaifoTheme.t.focusBorder
        Rectangle { visible: row.divider; width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
    }
    contentItem: Item {
        FaifoIcon {
            x: row.px(14)
            y: row.px(12)
            box: row.px(16)
            name: row.entry.choose ? "pull-request" : row.failure ? "warning" : row.entry.group === "done" ? "check" : "chat"
            color: row.offline ? FaifoTheme.t.textMuted : row.failure ? FaifoTheme.t.danger
                 : row.entry.group === "done" ? FaifoTheme.t.success : FaifoTheme.t.accentText
        }
        Column {
            id: texts
            x: row.px(42)
            y: row.px(11)
            width: tools.x - x - row.px(12)
            spacing: row.px(3)
            FlowText {
                width: parent.width
                size: 14
                font.weight: row.entry.isNew ? Font.DemiBold : Font.Normal
                color: FaifoTheme.t.textMain
                text: row.entry.title
            }
            Repeater {
                model: row.entry.lines
                FlowText {
                    required property string modelData
                    objectName: "attentionRequest-" + row.entry.key
                    width: texts.width
                    size: 13
                    color: FaifoTheme.t.textMain
                    text: modelData
                }
            }
            FlowText {
                id: meta
                width: parent.width
                size: 12
                text: [row.entry.detail, row.entry.conversation && "@agent/" + row.entry.conversation, row.entry.repo, row.entry.machine, row.entry.when].filter(t => t).join(" · ")
                      + (row.entry.more ? " · " + row.entry.more + " more in this conversation" : "")
                      + (row.entry.also.length ? " · Also asked in @agent/" + row.entry.also.join(", @agent/") : "")
            }
        }
        Row {
            id: tools
            anchors.right: parent.right
            anchors.rightMargin: row.px(10)
            anchors.verticalCenter: parent.verticalCenter
            spacing: row.px(6)
            Rectangle {
                visible: row.entry.isNew
                anchors.verticalCenter: parent.verticalCenter
                width: row.px(7)
                height: width
                radius: width / 2
                color: FaifoTheme.t.accentText
            }
            FaifoButton {
                objectName: "attentionDismiss-" + row.entry.key
                visible: row.failure
                enabled: !row.offline
                text: "Dismiss"
                variant: FaifoTheme.ButtonVariant.Ghost
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: row.dismissed()
            }
            FaifoIcon { anchors.verticalCenter: parent.verticalCenter; name: "chevron-right"; box: row.px(14); color: FaifoTheme.t.textMuted }
        }
    }
}
