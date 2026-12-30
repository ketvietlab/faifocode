// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo

// A machine in the sidebar (concept, specs/003): a heading over its repositories, not a level of
// the tree. The repositories below keep the columns they have when only this Mac is listed. The
// heading names the machine, says how it is reached and, when it is not connected, why.
Item {
    id: header

    property string name
    // "SSH" or "Relay"; empty for this computer.
    property string route: ""
    // "connected", "reconnecting", "offline", "update" or "elsewhere" (open in another window).
    property string status: "connected"
    property bool expanded: true
    // A line above every machine but the first.
    property bool divider: true
    // The only machine listed: its heading has no fold and no route.
    property bool alone: false
    // What waits for the user in the machine's repositories, said while they are folded.
    property int waiting: 0
    readonly property bool remote: route !== ""
    readonly property bool away: status !== "connected"
    readonly property string statusText: ({ reconnecting: "Reconnecting…", offline: "Offline",
                                            update: "Update needed", elsewhere: "In another window" })[status] || ""
    readonly property string buttonText: ({ offline: "Connect", update: "Update", elsewhere: "Show" })[status] || ""
    readonly property bool hot: hover.hovered || fold.visualFocus || add.visualFocus || more.visualFocus
    readonly property real lead: divider ? px(8) : 0
    readonly property bool repair: buttonText !== "" && expanded
    readonly property string repairText: ({ offline: "Offline since 14:02", update: "Update needed",
                                            elsewhere: "In another window" })[status] || ""
    signal toggled(bool expanded)
    signal addRequested()
    signal connectRequested()
    signal menuRequested(var anchor)

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    implicitWidth: px(240)
    implicitHeight: lead + px(34) + (repair ? px(34) : 0)

    HoverHandler { id: hover }

    readonly property string detailText: repair ? route : away ? statusText : alone ? "" : route
    readonly property real detailRoom: detailText ? Math.min(detailMetrics.advanceWidth + 2, px(100)) + px(6) : 0
    TextMetrics {
        id: detailMetrics
        text: header.detailText
        font.family: FaifoTheme.fontFamily
        font.pixelSize: header.px(12)
    }

    Rectangle {
        visible: header.divider
        y: header.px(3)
        width: parent.width
        height: 1
        color: FaifoTheme.t.sidebarBorder
    }

    Basic.AbstractButton {
        id: fold
        y: header.lead
        width: parent.width
        height: header.px(34)
        enabled: !header.alone
        hoverEnabled: true
        Accessible.role: Accessible.Button
        Accessible.name: header.name + (header.remote ? ", " + header.route : "")
        Accessible.description: [header.away ? header.statusText : "Connected",
                                 header.expanded ? "Expanded" : "Collapsed"].join(", ")
        onClicked: header.toggled(!header.expanded)
        FaifoToolTip {
            visible: fold.hovered && label.truncated
            text: header.name
        }
        background: Rectangle {
            radius: header.px(6)
            color: fold.hovered && !header.alone ? FaifoTheme.t.surfaceHover : "transparent"
            border.width: fold.visualFocus ? 2 : 0
            border.color: FaifoTheme.t.focusBorder
        }
        contentItem: Item {
            // The fold arrow takes the icon's place under the pointer and while folded.
            FaifoIcon {
                visible: !mark.visible
                x: header.px(6)
                anchors.verticalCenter: parent.verticalCenter
                name: "chevron-down"
                rotation: header.expanded ? 0 : -90
                box: header.px(14)
                color: FaifoTheme.t.textSecondary
            }
            FaifoIcon {
                id: mark
                visible: header.alone || (header.expanded && !header.hot)
                x: header.px(6)
                anchors.verticalCenter: parent.verticalCenter
                name: header.remote ? "terminal" : "display"
                box: header.px(14)
                color: header.away ? FaifoTheme.t.textMuted : FaifoTheme.t.textSecondary
            }
            Text {
                id: label
                x: header.px(26)
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, Math.max(0, trailing.x - header.px(8) - x - header.detailRoom))
                text: header.name
                elide: Text.ElideMiddle
                color: header.away ? FaifoTheme.t.textSecondary : FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: header.px(13)
                font.weight: Font.DemiBold
            }
            // The route while connected, and what is wrong otherwise.
            Text {
                id: detail
                objectName: "machineStatus-" + header.name
                visible: text !== ""
                anchors.left: label.right
                anchors.leftMargin: header.px(6)
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(0, header.detailRoom - header.px(6))
                text: header.detailText
                elide: Text.ElideRight
                color: header.status === "connected" ? FaifoTheme.t.textMuted : FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: header.px(12)
            }
        }
    }

    Row {
        id: trailing
        anchors.right: parent.right
        anchors.rightMargin: header.px(4)
        y: header.lead
        height: header.px(34)
        spacing: header.px(2)

        FaifoBadge {
            visible: !header.expanded && header.waiting > 0
            anchors.verticalCenter: parent.verticalCenter
            text: header.waiting
            tone: FaifoTheme.BadgeTone.Accent
        }
        FaifoIconButton {
            id: more
            visible: header.remote && header.hot
            anchors.verticalCenter: parent.verticalCenter
            controlSize: FaifoTheme.ControlSize.Small
            iconName: "more"
            text: "Machine actions"
            onClicked: header.menuRequested(more)
        }
        FaifoIconButton {
            id: add
            visible: !header.away
            anchors.verticalCenter: parent.verticalCenter
            controlSize: FaifoTheme.ControlSize.Small
            iconName: "plus"
            text: "Add repository on " + header.name
            onClicked: header.addRequested()
        }
    }

    Item {
        visible: header.repair
        y: header.lead + header.px(32)
        x: header.px(26)
        width: parent.width - x - header.px(4)
        height: header.px(30)

        Text {
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width - repairButton.width - header.px(6)
            text: header.repairText
            elide: Text.ElideRight
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: header.px(12)
        }
        FaifoButton {
            id: repairButton
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            controlSize: FaifoTheme.ControlSize.Small
            text: header.buttonText
            onClicked: header.connectRequested()
        }
    }
}
