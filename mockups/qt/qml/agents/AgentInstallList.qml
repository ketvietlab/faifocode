// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import FaifoCodeMock
import "AgentInstalls.js" as Installs

// Settings → Providers in the self-install states: the five agents, the card under the one
// being set up.
Column {
    id: list

    required property var window

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    spacing: px(8)

    Text {
        width: parent.width
        wrapMode: Text.Wrap
        text: "You install agents yourself. FaifoCode never downloads or updates them."
        color: FaifoTheme.t.textSecondary
        font.family: FaifoTheme.fontFamily
        font.pixelSize: list.px(13)
    }
    Repeater {
        model: Installs.order
        Column {
            id: row
            required property string modelData
            readonly property var agent: Installs.agents[modelData]
            readonly property bool open: list.window.installAgent === modelData
                                         && list.window.installState !== "none"
            width: list.width
            spacing: list.px(6)
            Item {
                width: parent.width
                height: list.px(34)
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - side.width - list.px(10)
                    elide: Text.ElideRight
                    text: row.agent.name + " · " + row.agent.vendor
                    color: FaifoTheme.t.textMain
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: list.px(14)
                    font.weight: Font.Medium
                }
                FaifoButton {
                    id: side
                    visible: !row.open
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    text: "Set up"
                    controlSize: FaifoTheme.ControlSize.Small
                    Accessible.name: "Set up " + row.agent.name
                    onClicked: {
                        list.window.installAgent = row.modelData
                        list.window.installState = "install"
                    }
                }
            }
            Loader {
                active: row.open
                visible: active
                width: parent.width
                sourceComponent: AgentInstallCard {
                    window: list.window
                    inSettings: true
                }
            }
        }
    }
}
