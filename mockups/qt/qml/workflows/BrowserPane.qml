// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// One page that the conversation's agent works on: a picture that takes no input, with the agent's
// pointer. The tab carries the page's title and address, and Stop is the composer's.
Item {
    id: pane
    objectName: "browserPane"
    required property var window
    required property string pageId
    property bool showViewOnlyHint: true
    readonly property var browser: window.flows.browser
    readonly property var page: browser.page(pageId)
    readonly property bool refused: !!page && page.refused
    readonly property bool ended: !!page && page.ended !== ""
    readonly property bool pictured: !!page && page.picture
    readonly property bool live: pictured && !ended
    // The page's shape is known before its first picture, so the picture does not move the layout.
    readonly property real pictureScale: Math.min(1, width / browser.viewport.width, height / browser.viewport.height)
    readonly property var reasons: ({ closed: "The agent closed this page", turn_ended: "The turn ended", browser_exited: "The browser stopped unexpectedly", crashed: "The page stopped working" })
    readonly property bool failure: ended && ["browser_exited", "crashed"].includes(page.ended)
    // Whose pointer it is, as the composer names the provider.
    required property string agentName
    clip: true
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    function look() { if (live) browser.look(pageId) }
    onLiveChanged: look()
    onPageIdChanged: look()
    Component.onCompleted: look()

    Rectangle {
        id: picture
        objectName: "browserPicture"
        visible: !!pane.page && !pane.refused
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.floor(pane.browser.viewport.width * pane.pictureScale)
        height: Math.floor(pane.browser.viewport.height * pane.pictureScale)
        color: FaifoTheme.t.panelBgSubtle
        Accessible.role: Accessible.Graphic
        Accessible.name: "Picture of " + pane.browser.nameOf(pane.pageId)

        Item {
            anchors.fill: parent
            clip: true
            BrowserSamplePage {
                objectName: "browserSample"
                visible: pane.pictured
                sample: pane.pageId
                filtered: !!pane.page && pane.page.filtered
                opened: !!pane.page && pane.page.opened
                transformOrigin: Item.TopLeft
                scale: pane.pictureScale
                opacity: pane.ended ? 0.45 : 1
            }
        }
        Rectangle { y: parent.height; width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
        Column {
            objectName: "browserWaiting"
            visible: !pane.pictured && !pane.ended
            anchors.centerIn: parent
            width: parent.width - pane.px(24)
            spacing: pane.px(10)
            FaifoActivityIndicator { anchors.horizontalCenter: parent.horizontalCenter }
            FlowText {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                color: FaifoTheme.t.textMuted
                text: "Waiting for the first picture"
            }
        }
        // Why the picture stands still, on the picture itself.
        Rectangle {
            objectName: "browserEnded"
            visible: pane.ended
            anchors.centerIn: parent
            width: Math.min(parent.width - pane.px(24), why.implicitWidth + pane.px(32))
            height: why.implicitHeight + pane.px(20)
            radius: pane.px(8)
            color: FaifoTheme.t.panelBg
            border.color: pane.failure ? FaifoTheme.t.warningBorder : FaifoTheme.t.panelBorder
            Accessible.role: Accessible.AlertMessage
            Accessible.name: reason.text
            Column {
                id: why
                anchors.centerIn: parent
                spacing: pane.px(2)
                FlowText {
                    id: reason
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Math.min(Math.ceil(implicitWidth), picture.width - pane.px(56))
                    horizontalAlignment: Text.AlignHCenter
                    color: pane.failure ? FaifoTheme.t.warning : FaifoTheme.t.textMain
                    font.weight: Font.Medium
                    text: pane.page ? pane.reasons[pane.page.ended] || "" : ""
                }
                FlowText {
                    anchors.horizontalCenter: parent.horizontalCenter
                    size: 12
                    color: FaifoTheme.t.textMuted
                    text: "Last picture"
                }
            }
        }

        HoverHandler { id: over }
        FaifoToolTip { visible: pane.showViewOnlyHint && over.hovered && pane.live; text: "View only" }
    }

    BrowserAgentPointer {
        objectName: "browserPointer"
        readonly property var at: pane.browser.pointer
        visible: pane.live && !!at && at.page === pane.pageId
        target: at ? Qt.point(picture.x + at.x * pane.pictureScale, picture.y + at.y * pane.pictureScale) : Qt.point(0, 0)
        action: at ? at.action : ""
        agentName: pane.agentName
    }

    FaifoEmptyState {
        objectName: "browserRefused"
        visible: pane.refused
        x: pane.px(16)
        y: pane.px(40)
        width: parent.width - 2 * x
        iconName: "shield"
        title: "This website is not allowed"
        message: "The agent asked for " + (pane.page ? pane.page.origin : "") + ". Your browser settings allow only some websites, so the page was not loaded."
        actionText: "Open browser settings"
        onActionTriggered: pane.window.showScreen("settings/browser")
    }
}
