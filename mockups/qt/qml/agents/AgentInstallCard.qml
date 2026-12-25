// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo
import FaifoCodeMock
import "AgentInstalls.js" as Installs

// An agent the user installs, above the composer and in Settings → Providers: three steps
// (install, press Return, sign in), the vendor and its terms before the command, and one
// primary action. FaifoCode types a command into a terminal; it never presses Return.
Rectangle {
    id: card

    required property var window
    property string agentId: window.installAgent
    property string phase: window.installState
    property bool inSettings: false
    // Above the composer: the most height the card may take, 0 for none. Past it the text and
    // the command scroll, and the buttons stay in view.
    property real maximumHeight: 0

    readonly property var agent: Installs.agents[agentId] || Installs.agents.claude
    // Which of the three steps is current: 0 install, 1 press Return, 2 sign in, 3 done.
    readonly property int stage: phase === "waiting" ? 1 : phase === "detected" ? 2 : phase === "ready" ? 3 : 0
    readonly property bool stepped: ["install", "waiting", "detected", "node", "notfound"].indexOf(phase) >= 0
    readonly property string command: phase === "detected" ? agent.signIn
        : phase === "damaged" ? agent.repair : agent.install
    // What "Type in Terminal" last put in the terminal, shown while waiting for Return.
    property string typedCommand: ""
    readonly property string badgeText: ({
        none: "Not installed", install: "Not installed", waiting: "Waiting for you", detected: "Sign in",
        notfound: "Not found yet", outdated: "Update needed", newer: "Newer than tested",
        node: "Node.js needed", damaged: "Repair needed", ready: "Ready" })[phase] || ""
    readonly property int badgeTone: phase === "ready" ? FaifoTheme.BadgeTone.Success
        : phase === "detected" || phase === "waiting" ? FaifoTheme.BadgeTone.Accent
        : phase === "outdated" || phase === "damaged" ? FaifoTheme.BadgeTone.Danger : FaifoTheme.BadgeTone.Warning
    readonly property string heading: ({
        none: "Choose an agent to start",
        install: "Install " + agent.name,
        waiting: "Now press Return in the Terminal",
        detected: agent.name + " is installed. Sign in next",
        notfound: "Can't find " + agent.name + " yet",
        outdated: agent.name + " " + agent.old + " is too old",
        newer: agent.name + " " + agent.newer + " is newer than tested",
        node: "Install Node.js first",
        damaged: agent.name + " needs repair",
        ready: agent.name + " is ready" })[phase] || ""
    readonly property string body: ({
        none: "FaifoCode runs agents you install yourself. You need the agent's account; most also need Node.js.",
        install: agent.latestOnly
            ? "The vendor's installer gets the latest version, which may be newer than the one tested (" + agent.tested + ")."
            : "This installs version " + agent.tested + ", the one FaifoCode is tested with."
              + (agent.size ? " " + agent.size : ""),
        waiting: "The command is typed in the Terminal. Nothing runs until you press Return.",
        detected: "Found " + agent.name + " " + agent.tested + ", not signed in yet. Signing in uses your own " + agent.account + ".",
        notfound: agent.readsFolder
            ? "Did the command finish without errors? If not, fix what it reports and run it again."
            : "Did the command finish without errors? If it did, open a new Terminal or restart FaifoCode so it sees the new program.",
        outdated: "FaifoCode needs " + agent.minimum + " or newer. Updating keeps your sign-in and settings.",
        newer: "FaifoCode is tested up to " + agent.tested + ". It should work; some features may not.",
        node: agent.name + " is installed with npm, which comes with " + agent.nodeVersion + ". Install it, then check again.",
        damaged: "The install is unfinished, or its files were changed. FaifoCode won't run it until it is repaired.",
        ready: "Version " + agent.tested + " · " + agent.location })[phase] || ""

    readonly property color onAccent: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom,
        FaifoTheme.ButtonVariant.Primary, FaifoTheme.ControlSize.Small, false, false, true, false).text

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function go(next, id) {
        check = ""
        if (id)
            window.installAgent = id
        window.installState = next
    }
    // Check again always ends in an answer.
    property string check: ""
    Timer {
        id: answer
        interval: 1200
        onTriggered: {
            if (card.phase === "waiting" || card.phase === "notfound" || card.phase === "node")
                card.check = card.phase === "waiting" ? "Not installed yet. Press Return in the Terminal, then wait for it to finish."
                           : card.phase === "node" ? "Node.js is still not found." : "Still not found."
            else
                card.check = ""
        }
    }

    implicitHeight: column.implicitHeight + px(28)
                    + (actions.visible ? actions.implicitHeight + px(10) : 0)
    height: maximumHeight > 0 ? Math.min(implicitHeight, maximumHeight) : implicitHeight
    radius: px(8)
    color: FaifoTheme.t.panelBg
    border.width: 1
    border.color: phase === "waiting" || phase === "detected" ? FaifoTheme.t.accent : FaifoTheme.t.panelBorder
    Accessible.role: Accessible.Grouping
    Accessible.name: title.text

    component Body: Text {
        width: parent.width
        wrapMode: Text.Wrap
        color: FaifoTheme.t.textSecondary
        font.family: FaifoTheme.fontFamily
        font.pixelSize: card.px(13)
    }

    Flickable {
        id: content
        x: card.px(16)
        y: card.px(14)
        width: card.width - 2 * x
        height: card.height - card.px(28)
                - (actions.visible ? actions.implicitHeight + card.px(10) : 0)
        contentWidth: width
        contentHeight: column.implicitHeight
        interactive: contentHeight > height + 1
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        Basic.ScrollBar.vertical: Basic.ScrollBar {
            policy: content.interactive ? Basic.ScrollBar.AlwaysOn : Basic.ScrollBar.AlwaysOff
        }

    Column {
        id: column
        width: content.width - (content.interactive ? card.px(10) : 0)
        spacing: card.px(10)

        Item {
            width: parent.width
            height: Math.max(title.implicitHeight, badge.height, another.visible ? another.height : 0)
            // Beside the title, not under the buttons: a short window has no row to spare.
            FaifoButton {
                id: another
                visible: card.phase !== "none" && card.phase !== "ready" && !card.inSettings
                anchors.right: badge.left
                anchors.rightMargin: card.px(8)
                text: "Choose another agent"
                variant: FaifoTheme.ButtonVariant.Ghost
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: card.go("none")
            }
            Text {
                id: title
                width: parent.width - badge.width - card.px(10)
                       - (another.visible ? another.width + card.px(8) : 0)
                wrapMode: Text.Wrap
                text: card.heading
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(15)
                font.weight: Font.Medium
            }
            FaifoBadge {
                id: badge
                anchors.right: parent.right
                text: card.badgeText
                tone: card.badgeTone
            }
        }

        // Where the user is: install, press Return, sign in.
        Flow {
            visible: card.stepped
            width: parent.width
            spacing: card.px(14)
            Repeater {
                model: ["Type command", "Press Return", "Sign in"]
                Row {
                    id: mark
                    required property string modelData
                    required property int index
                    readonly property bool done: index < card.stage
                    readonly property bool now: index === card.stage
                    spacing: card.px(6)
                    Rectangle {
                        width: card.px(20)
                        height: width
                        radius: width / 2
                        color: mark.now ? FaifoTheme.t.accent : FaifoTheme.t.panelBgSubtle
                        border.color: mark.now ? FaifoTheme.t.accent : FaifoTheme.t.panelBorder
                        Text {
                            anchors.centerIn: parent
                            visible: !mark.done
                            text: mark.index + 1
                            color: mark.now ? card.onAccent : FaifoTheme.t.textSecondary
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: card.px(12)
                            font.weight: Font.Medium
                        }
                        FaifoIcon {
                            anchors.centerIn: parent
                            visible: mark.done
                            box: card.px(12)
                            name: "success"
                            color: FaifoTheme.t.success
                        }
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: mark.modelData
                        color: mark.now ? FaifoTheme.t.textMain : FaifoTheme.t.textMuted
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: card.px(12)
                        font.weight: mark.now ? Font.Medium : Font.Normal
                    }
                }
            }
        }

        Body { text: card.body }

        // No agent yet: pick one. Each row says what it needs.
        Column {
            visible: card.phase === "none"
            width: parent.width
            spacing: card.px(6)
            Repeater {
                model: Installs.order
                Rectangle {
                    id: choice
                    required property string modelData
                    readonly property var entry: Installs.agents[modelData]
                    width: parent.width
                    height: Math.max(words.height, pick.height) + card.px(12)
                    radius: card.px(6)
                    color: FaifoTheme.t.panelBgSubtle
                    border.color: FaifoTheme.t.panelBorder
                    Column {
                        id: words
                        x: card.px(10)
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - pick.width - card.px(30)
                        Body {
                            color: FaifoTheme.t.textMain
                            text: choice.entry.name + " · " + choice.entry.vendor
                        }
                        Body {
                            font.pixelSize: card.px(12)
                            text: (choice.entry.node ? "Node.js · " : "") + choice.entry.account
                        }
                    }
                    FaifoButton {
                        id: pick
                        anchors.right: parent.right
                        anchors.rightMargin: card.px(8)
                        anchors.verticalCenter: parent.verticalCenter
                        text: "Set up"
                        controlSize: FaifoTheme.ControlSize.Small
                        Accessible.name: "Set up " + choice.entry.name
                        onClicked: card.go("install", choice.modelData)
                    }
                }
            }
        }

        // Whose software this is and their terms, before any command.
        Flow {
            visible: card.phase === "install" || card.phase === "outdated" || card.phase === "newer"
                     || card.phase === "node" || card.phase === "notfound" || card.phase === "damaged"
            width: parent.width
            spacing: card.px(4)
            Text {
                height: card.px(28)
                verticalAlignment: Text.AlignVCenter
                text: "From " + card.agent.vendor + " · terms:"
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(12)
            }
            Repeater {
                model: card.agent.terms
                AgentTermsLink {
                    required property var modelData
                    link: modelData
                    window: card.window
                }
            }
        }

        FaifoCodeBlock {
            visible: ["install", "outdated", "newer", "notfound", "detected", "damaged"].indexOf(card.phase) >= 0
            width: parent.width
            code: card.command
            language: "shell"
            onCopiedToClipboard: card.window.notify("Copied the command")
        }

        // What the Terminal shows now, and the one key that runs it.
        Rectangle {
            visible: card.phase === "waiting"
            width: parent.width
            height: typed.height + card.px(20)
            radius: card.px(6)
            color: FaifoTheme.t.panelBgSubtle
            border.color: FaifoTheme.t.panelBorder
            Column {
                id: typed
                x: card.px(10)
                y: card.px(10)
                width: parent.width - 2 * x
                spacing: card.px(8)
                Text {
                    width: parent.width
                    wrapMode: Text.WrapAnywhere
                    textFormat: Text.PlainText
                    text: "$ " + (card.typedCommand || card.agent.install) + "▏"
                    color: FaifoTheme.t.textMain
                    font.family: FaifoTheme.monoFontFamily
                    font.pixelSize: card.px(12)
                }
            }
        }

        Rectangle {
            visible: card.phase === "waiting"
            width: parent.width
            height: press.height + card.px(20)
            radius: card.px(6)
            color: FaifoTheme.t.accentSubtle
            border.color: FaifoTheme.t.accent
            Flow {
                id: press
                x: card.px(10)
                y: card.px(10)
                width: parent.width - 2 * x
                spacing: card.px(10)
                Rectangle {
                    width: key.implicitWidth + card.px(24)
                    height: card.px(32)
                    radius: card.px(6)
                    color: FaifoTheme.t.accent
                    Text {
                        id: key
                        anchors.centerIn: parent
                        text: "Return ⏎"
                        color: card.onAccent
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: card.px(15)
                        font.weight: Font.DemiBold
                    }
                }
                Text {
                    height: card.px(32)
                    width: Math.min(implicitWidth, press.width)
                    verticalAlignment: Text.AlignVCenter
                    wrapMode: Text.Wrap
                    text: "Click in the Terminal, then press this key"
                    color: FaifoTheme.t.accentText
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: card.px(14)
                    font.weight: Font.Medium
                }
            }
        }

        Row {
            visible: card.phase === "waiting"
            spacing: card.px(8)
            FaifoActivityIndicator { anchors.verticalCenter: parent.verticalCenter }
            Text {
                text: "FaifoCode notices when it's installed and moves to sign in."
                width: Math.min(implicitWidth, column.width - card.px(40))
                wrapMode: Text.Wrap
                color: FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(12)
            }
        }

        Body {
            visible: card.check !== ""
            text: card.check
            color: FaifoTheme.t.danger
        }

    }
    }

    Column {
        id: actions
        visible: card.phase !== "none"
        x: content.x
        anchors.bottom: parent.bottom
        anchors.bottomMargin: card.px(14)
        width: content.width
        spacing: card.px(10)

        // The one next step, and beside "Type in Terminal" what it does.
        Flow {
            visible: card.phase !== "none"
            width: parent.width
            spacing: card.px(10)
            FaifoButton {
                id: typeButton
                visible: ["install", "outdated", "notfound", "detected", "damaged"].indexOf(card.phase) >= 0
                text: "Type in Terminal"
                iconName: "terminal"
                variant: FaifoTheme.ButtonVariant.Primary
                Accessible.description: "Opens a terminal with the command typed; press Return to run it. FaifoCode never presses Return."
                onClicked: {
                    card.window.notify("Opened a terminal with the command typed. Press Return to run it.")
                    card.typedCommand = card.command
                    if (card.phase !== "detected")
                        card.go("waiting")
                    else
                        card.go("ready")
                }
            }
            Text {
                visible: typeButton.visible
                height: typeButton.height
                width: Math.min(implicitWidth, actions.width)
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.Wrap
                text: "FaifoCode types it. <b>You press Return</b> to run it."
                textFormat: Text.StyledText
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(13)
            }
        }
        Flow {
            visible: ["node", "newer", "waiting", "notfound", "outdated"].indexOf(card.phase) >= 0
            width: parent.width
            spacing: card.px(8)
            FaifoButton {
                visible: card.phase === "node"
                text: "Get Node.js"
                iconName: "arrow-up-right"
                variant: FaifoTheme.ButtonVariant.Primary
                onClicked: card.window.notify("Opens https://nodejs.org/en/download")
            }
            FaifoButton {
                visible: card.phase === "newer"
                text: "Keep using " + card.agent.newer
                variant: FaifoTheme.ButtonVariant.Primary
                onClicked: card.go("ready")
            }
            FaifoButton {
                visible: card.phase === "newer" && !card.agent.latestOnly
                text: "Type " + card.agent.tested + " install in Terminal"
                iconName: "terminal"
                onClicked: {
                    card.window.notify("Opened a terminal with the command typed. Press Return to run it.")
                    card.typedCommand = card.command
                    card.go("waiting")
                }
            }
            FaifoButton {
                visible: card.phase === "waiting"
                text: "Type it again"
                iconName: "terminal"
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: card.window.notify("Typed again. Press Return to run it.")
            }
            FaifoButton {
                visible: ["waiting", "notfound", "node", "outdated"].indexOf(card.phase) >= 0
                text: "Check again"
                variant: FaifoTheme.ButtonVariant.Ghost
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: {
                    card.check = "Checking…"
                    answer.restart()
                }
            }
        }
    }
}
