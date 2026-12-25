// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import FaifoCodeMock
import "AgentDownloads.js" as Downloads

// An agent that FaifoCode downloads, above the composer (AgentDownloads.cards): what happened,
// what a download is and whose terms cover it, the progress, and one next step.
Rectangle {
    id: card

    required property string setupId
    required property var window
    // Inside the upgrade dialog, which carries the title and the frame.
    property bool inDialog: false
    signal acted
    readonly property var state_: Downloads.cards[setupId] || ({})
    readonly property var vendor: Downloads.vendors[state_.provider] || Downloads.vendors.claude
    readonly property bool progressing: state_.total !== undefined
    property real done: state_.progress || 0
    // Check again always ends in an answer: "checking", then what is still reported.
    property string check: ""

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function tone(name) {
        return name === "danger" ? FaifoTheme.BadgeTone.Danger : name === "success" ? FaifoTheme.BadgeTone.Success
             : name === "accent" ? FaifoTheme.BadgeTone.Accent : name === "neutral" ? FaifoTheme.BadgeTone.Neutral
             : FaifoTheme.BadgeTone.Warning
    }
    // The mock's transfer only moves after a click, so a state opened by name stays put.
    property bool moving: false
    function act(action) {
        const provider = state_.provider
        acted()
        if (action === "download") {
            done = 0
            window.setProviderIssue(provider, provider === "claude" ? "dl-progress" : "")
            if (provider === "claude")
                window.agentDownloading = true
            else
                window.notify("Downloading " + vendor.name + " " + vendor.version)
        } else if (action === "check") {
            check = "checking"
            answer.restart()
        } else if (action === "send") {
            window.setProviderIssue(provider, "")
            window.notify(vendor.name + " is working on your message")
        } else if (action === "latest") {
            window.setProviderIssue(provider, "")
            window.notify("Using " + vendor.name + " " + vendor.version)
        } else if (action === "hide") {
            window.hideSetup(provider)
        } else if (action.startsWith("switch:")) {
            window.switchProvider(action.slice(7))
        } else if (action.startsWith("settings/")) {
            window.showScreen(action)
        }
    }

    Timer {
        id: answer
        interval: 1200
        onTriggered: card.check = "still"
    }
    Timer {
        running: card.setupId === "dl-progress" && card.window.agentDownloading
        repeat: true
        interval: 600
        onTriggered: {
            card.done = Math.min(card.state_.total, card.done + 27)
            if (card.done >= card.state_.total) {
                card.window.agentDownloading = false
                card.window.setProviderIssue("claude", "dl-ready")
            }
        }
    }
    onSetupIdChanged: {
        check = ""
        done = window.agentDownloading ? 0 : (state_.progress || 0)
    }

    width: parent ? parent.width : 0
    implicitHeight: column.implicitHeight + (inDialog ? 0 : px(28))
    radius: px(8)
    color: inDialog ? "transparent" : FaifoTheme.t.panelBg
    border.width: inDialog ? 0 : 1
    border.color: state_.tone === "danger" ? FaifoTheme.t.dangerBorder : FaifoTheme.t.panelBorder
    Accessible.role: Accessible.Grouping
    Accessible.name: title.text

    component Fact: Column {
        property string label
        property string value
        spacing: card.px(2)
        Text {
            text: parent.label
            color: FaifoTheme.t.textMuted
            font.family: FaifoTheme.fontFamily
            font.pixelSize: card.px(12)
        }
        Text {
            text: parent.value
            color: FaifoTheme.t.textMain
            font.family: FaifoTheme.fontFamily
            font.pixelSize: card.px(13)
        }
    }
    component Line: Text {
        width: parent.width
        wrapMode: Text.Wrap
        color: FaifoTheme.t.textSecondary
        font.family: FaifoTheme.fontFamily
        font.pixelSize: card.px(13)
    }

    Column {
        id: column
        x: card.inDialog ? 0 : card.px(16)
        y: card.inDialog ? 0 : card.px(14)
        width: parent.width - 2 * x
        spacing: card.px(10)

        Row {
            visible: !card.inDialog
            width: parent.width
            spacing: card.px(10)
            Text {
                id: title
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, parent.width - badge.width - parent.spacing)
                elide: Text.ElideRight
                text: card.state_.title || ""
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(14)
                font.weight: Font.Medium
            }
            FaifoBadge {
                id: badge
                anchors.verticalCenter: parent.verticalCenter
                text: card.state_.badge || ""
                tone: card.tone(card.state_.tone)
            }
        }
        Line { text: card.state_.reason || "" }
        Line {
            visible: !!card.state_.error
            text: card.state_.error || ""
            font.family: FaifoTheme.monoFontFamily
            font.pixelSize: card.px(12)
        }
        Column {
            visible: card.progressing
            width: parent.width
            spacing: card.px(4)
            FaifoProgressBar {
                width: parent.width
                from: 0
                to: card.state_.total || 1
                value: card.done
                enabled: !card.state_.waiting
                Accessible.name: card.vendor.name + " download"
            }
            Line {
                text: Math.round(card.done) + " of " + card.state_.total + " MB"
                      + (card.state_.waiting ? " · paused" : "")
                font.pixelSize: card.px(12)
            }
        }
        Flow {
            visible: !!card.state_.facts
            width: parent.width
            spacing: card.px(24)
            Fact { label: "From"; value: card.vendor.vendor + " · " + card.vendor.host }
            Fact { label: "Version"; value: card.vendor.version }
            Fact { label: "Download"; value: card.vendor.size }
            AgentTermsLink { vendor: card.vendor; window: card.window }
        }
        Line {
            visible: !!card.state_.consent
            text: Downloads.laterVersions.replace("this Mac", card.state_.where || "this Mac")
        }
        Line {
            visible: card.check === "still"
            text: card.state_.still || ""
            color: FaifoTheme.t.danger
        }
        Flow {
            width: parent.width
            spacing: card.px(10)
            Repeater {
                model: card.state_.actions || []
                FaifoButton {
                    required property var modelData
                    required property int index
                    text: modelData[1] === "check" && card.check === "checking" ? "Checking…" : modelData[0]
                    enabled: !(modelData[1] === "check" && card.check === "checking")
                    iconName: modelData[1] === "download" ? "download" : ""
                    variant: index === 0 ? FaifoTheme.ButtonVariant.Primary : FaifoTheme.ButtonVariant.Ghost
                    onClicked: card.act(modelData[1])
                }
            }
        }
    }
}
