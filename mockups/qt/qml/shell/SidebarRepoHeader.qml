// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo

// A repository in the sidebar tree (concept): the root of its teams and conversations. A
// chevron that folds it, a folder, the name in small capitals, and how many conversations it
// holds. While something inside waits for the user, that number takes the count's place in the
// accent colour and opens the inbox by group. The action shows while the header is hovered or
// focused, left of the count, which stays.
Item {
    id: header

    property string name
    property bool expanded: true
    property bool selected: false
    // Space above every repository but the first.
    property bool divider: true
    property int count: 0
    // Conversations that wait for the user: a question, a failure, or finished and unread.
    property int waiting: 0
    // The same by what the user has to do ({ reply, check, done, total }); a decision that two
    // conversations show counts once.
    property var attention: ({ reply: 0, check: 0, done: 0, total: 0 })
    property string actionText: "New conversation"
    readonly property bool hot: hover.hovered || fold.visualFocus || action.visualFocus || badge.visualFocus || badgeMenu.visible
    readonly property real lead: divider ? px(6) : 0
    // The tree's columns: the chevron, the folder, then the name. The guide line of what the
    // repository holds runs under the chevron's centre.
    readonly property real guideLeft: px(13)
    readonly property real iconLeft: px(24)
    readonly property real textLeft: px(44)
    signal actionTriggered()
    signal attentionRequested(string group)
    // The user folds or unfolds it; the owner keeps the state.
    signal toggled(bool expanded)

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    implicitWidth: px(240)
    implicitHeight: lead + px(30)

    HoverHandler { id: hover }

    Basic.AbstractButton {
        id: fold
        y: header.lead
        width: parent.width
        height: header.px(30)
        hoverEnabled: true
        Accessible.name: header.name
        Accessible.description: (header.expanded ? "Expanded" : "Collapsed") + ", " + header.count
                                + (header.count === 1 ? " conversation" : " conversations")
                                + (header.waiting ? ", " + header.waiting + " waiting for you" : "")
        onClicked: header.toggled(!header.expanded)

        background: Rectangle {
            radius: header.px(6)
            color: fold.hovered ? FaifoTheme.t.surfaceHover : "transparent"
            border.width: fold.visualFocus ? 2 : 0
            border.color: FaifoTheme.t.focusBorder
        }

        contentItem: Item {
            FaifoIcon {
                x: header.px(8)
                anchors.verticalCenter: parent.verticalCenter
                name: "chevron-down"
                box: header.px(10)
                rotation: header.expanded ? 0 : -90
                color: FaifoTheme.t.textMuted
            }
            FaifoIcon {
                x: header.iconLeft
                anchors.verticalCenter: parent.verticalCenter
                name: header.expanded ? "folder-open" : "folder"
                box: header.px(14)
                color: FaifoTheme.t.textSecondary
            }
            Text {
                x: header.textLeft
                anchors.verticalCenter: parent.verticalCenter
                width: (header.hot ? trailing.x - header.px(26) : trailing.x) - header.px(8) - x
                text: header.name
                elide: Text.ElideMiddle
                // A label over the tree, quieter than the titles it holds.
                color: header.selected ? FaifoTheme.t.textMain : FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: header.px(12)
                font.weight: Font.DemiBold
                font.capitalization: Font.AllUppercase
                font.letterSpacing: header.px(0.4)
            }

            Row {
                id: trailing
                anchors.right: parent.right
                anchors.rightMargin: header.px(6)
                anchors.verticalCenter: parent.verticalCenter
                spacing: header.px(6)

                FaifoBadge {
                    id: countBadge
                    anchors.verticalCenter: parent.verticalCenter
                    text: header.attention.total || header.count
                    tone: header.attention.total ? FaifoTheme.BadgeTone.Accent : FaifoTheme.BadgeTone.Neutral
                }
            }
        }
    }

    // The badge as a button over the fold button, which draws it.
    Basic.AbstractButton {
        id: badge
        objectName: "repositoryAttention-" + header.name
        visible: header.attention.total > 0
        anchors.right: parent.right
        y: header.lead
        width: countBadge.width + header.px(12)
        height: header.px(30)
        hoverEnabled: true
        Accessible.name: header.attention.total + " waiting for you in " + header.name
        Accessible.description: "Opens the inbox by group"
        onClicked: badgeMenu.popup(badge, 0, badge.height)
        background: Rectangle {
            anchors.fill: parent
            anchors.margins: header.px(2)
            radius: header.px(6)
            color: "transparent"
            border.width: badge.visualFocus ? 2 : badge.hovered ? 1 : 0
            border.color: FaifoTheme.t.focusBorder
        }
        FaifoToolTip {
            visible: badge.hovered && !badgeMenu.visible
            text: header.attention.total + " waiting for you · " + header.count + (header.count === 1 ? " conversation" : " conversations")
        }
    }
    FaifoMenu {
        id: badgeMenu
        FaifoMenuItem {
            objectName: "attentionReply"
            text: "Needs a reply"
            iconName: "chat"
            shortcut: header.attention.reply
            enabled: header.attention.reply > 0
            onTriggered: header.attentionRequested("reply")
        }
        FaifoMenuItem {
            objectName: "attentionCheck"
            text: "To check"
            iconName: "warning"
            shortcut: header.attention.check
            enabled: header.attention.check > 0
            onTriggered: header.attentionRequested("check")
        }
        FaifoMenuItem {
            objectName: "attentionDone"
            text: "Finished, unread"
            iconName: "check"
            shortcut: header.attention.done
            enabled: header.attention.done > 0
            onTriggered: header.attentionRequested("done")
        }
        FaifoMenuSeparator {}
        FaifoMenuItem { text: "All in " + header.name; onTriggered: header.attentionRequested("") }
    }

    FaifoIconButton {
        id: action
        x: trailing.x - width - header.px(2)
        y: header.lead + (header.px(30) - height) / 2
        visible: header.hot
        controlSize: FaifoTheme.ControlSize.Small
        iconName: "plus"
        text: header.actionText
        onClicked: header.actionTriggered()
    }
}
