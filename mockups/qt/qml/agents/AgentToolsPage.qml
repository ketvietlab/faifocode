// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import FaifoCodeMock
import "AgentDownloads.js" as Downloads

// Settings → Agent tools (AgentDownloads.pages): one row per agent with the copy in use, the
// download it offers and whose terms cover it, and the next step.
Column {
    id: page

    required property var window
    readonly property var model_: Downloads.pages[window.agentToolsState] || Downloads.pages[""]
    spacing: px(14)
    // A narrow window or a large zoom stacks each row instead of squeezing three columns.
    readonly property bool narrow: width < px(560)

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function tone(name) {
        return name === "danger" ? FaifoTheme.BadgeTone.Danger : name === "success" ? FaifoTheme.BadgeTone.Success
             : name === "accent" ? FaifoTheme.BadgeTone.Accent : name === "warning" ? FaifoTheme.BadgeTone.Warning
             : FaifoTheme.BadgeTone.Neutral
    }

    component Line: Text {
        width: parent.width
        wrapMode: Text.Wrap
        color: FaifoTheme.t.textSecondary
        font.family: FaifoTheme.fontFamily
        font.pixelSize: page.px(13)
    }
    component Rule: Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }

    Line { text: page.model_.intro }
    Line {
        visible: page.model_.rows.some(row => row[5] && row[5].facts)
        text: Downloads.laterVersions
    }
    FaifoButton {
        visible: !!page.model_.cleanup
        text: page.model_.cleanup || ""
        controlSize: FaifoTheme.ControlSize.Small
        onClicked: page.window.notify("Previous versions deleted")
    }
    Rule {}
    Repeater {
        model: page.model_.rows
        Column {
            id: agentRow
            required property var modelData
            readonly property var vendor: Downloads.vendors[modelData[0]]
            readonly property var options: modelData[5] || ({})
            width: page.width
            spacing: page.px(14)

            Flow {
                width: parent.width
                spacing: page.narrow ? page.px(8) : page.px(14)
                Column {
                    width: page.narrow ? parent.width : page.px(150)
                    spacing: page.px(2)
                    Text {
                        text: agentRow.vendor.name
                        color: FaifoTheme.t.textMain
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: page.px(14)
                        font.weight: Font.Medium
                    }
                    Text {
                        visible: !agentRow.options.facts
                        text: agentRow.vendor.vendor
                        color: FaifoTheme.t.textMuted
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: page.px(12)
                    }
                    AgentTermsLink {
                        x: -leftPadding
                        visible: !!agentRow.options.facts
                        vendor: agentRow.vendor
                        window: page.window
                    }
                }
                Column {
                    width: page.narrow ? parent.width : parent.width - page.px(150 + 180) - 2 * parent.spacing
                    spacing: page.px(6)
                    FaifoBadge { text: agentRow.modelData[1]; tone: page.tone(agentRow.modelData[2]) }
                    Line { text: agentRow.modelData[3] }
                    FaifoProgressBar {
                        visible: agentRow.options.progress !== undefined
                        width: parent.width
                        value: agentRow.options.progress || 0
                        enabled: !agentRow.options.waiting
                        Accessible.name: agentRow.vendor.name + " download"
                    }
                }
                Flow {
                    width: page.narrow ? parent.width : page.px(180)
                    spacing: page.px(4)
                    Repeater {
                        model: agentRow.modelData[4]
                        // Wide, each button takes its own line at the right edge.
                        Item {
                            id: slot
                            required property string modelData
                            required property int index
                            width: page.narrow ? button.implicitWidth : page.px(180)
                            height: button.implicitHeight
                            FaifoButton {
                                id: button
                                anchors.right: parent.right
                                text: slot.modelData
                                variant: slot.index === 0 ? FaifoTheme.ButtonVariant.Secondary
                                                          : FaifoTheme.ButtonVariant.Ghost
                                controlSize: FaifoTheme.ControlSize.Small
                                Accessible.name: slot.modelData + " " + agentRow.vendor.name
                                onClicked: page.window.notify(slot.modelData + ": " + agentRow.vendor.name)
                            }
                        }
                    }
                }
            }
            Rule {}
        }
    }
}
