// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo

// A stand-in for the separate browser window. The fixture shares the page and agent pointer
// with the in-app preview. Qt supplies this window's frame during interactive review.
Window {
    id: chrome
    required property var window
    property string pageId: ""
    readonly property var browser: window.flows.browser
    readonly property var page: browser.page(pageId)
    title: browser.nameOf(pageId) + " — Chrome"
    width: 1000
    height: 660
    minimumWidth: 480
    minimumHeight: 350
    color: FaifoTheme.t.pageBg
    onClosing: browser.closeAll("closed")

    onPageChanged: if (visible && (!page || page.ended)) hide()

    Column {
        anchors.fill: parent
        Rectangle {
            width: parent.width
            height: chrome.window.px(76)
            color: FaifoTheme.t.panelBg
            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: FaifoTheme.t.panelBorder
            }
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: chrome.window.px(12)
                spacing: chrome.window.px(8)
                RowLayout {
                    Layout.fillWidth: true
                    spacing: chrome.window.px(8)
                    FlowText {
                        Layout.fillWidth: true
                        font.weight: Font.Medium
                        text: chrome.title
                    }
                    FlowText {
                        color: FaifoTheme.t.textMuted
                        text: "Temporary profile"
                    }
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: chrome.window.px(30)
                    radius: height / 2
                    color: FaifoTheme.t.panelBgSubtle
                    border.color: FaifoTheme.t.panelBorder
                    Row {
                        anchors.left: parent.left
                        anchors.leftMargin: chrome.window.px(12)
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: chrome.window.px(8)
                        FaifoIcon {
                            anchors.verticalCenter: parent.verticalCenter
                            name: "globe"
                            color: FaifoTheme.t.textMuted
                        }
                        FlowText {
                            anchors.verticalCenter: parent.verticalCenter
                            text: chrome.page ? chrome.page.origin + chrome.page.path : ""
                        }
                    }
                }
            }
        }
        BrowserPane {
            width: parent.width
            height: parent.height - y
            window: chrome.window
            pageId: chrome.pageId
            agentName: window.providerName(window.conversation.providerId || "claude")
            showViewOnlyHint: false
        }
    }
}
