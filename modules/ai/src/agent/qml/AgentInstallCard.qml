// SPDX-License-Identifier: MPL-2.0
import Faifo
import QtQuick
import Faifo as Kit
import QtQuick.Controls.Basic as Basic

// An agent the user installs, above the composer (mockups/qt AgentInstallCard): three steps
// (install, press Return, sign in), the vendor and its terms before the command, and one
// primary action. FaifoCode types a command into a terminal; it never presses Return.
// `install` is an install_guide card; phase "none" is the chooser.
Rectangle {
    id: card
    objectName: "agentInstallCard"

    required property var shell
    required property var install
    // Above the composer: the most height the card may take, 0 for none. Past it the text and
    // the command scroll, and the buttons stay in view.
    property real maximumHeight: 0
    // Inside the guide dialog, which carries the frame.
    property bool inDialog: false
    signal hideRequested()

    readonly property string provider: install.provider || ""
    readonly property string phase: install.phase || ""
    readonly property int stage: install.stage === undefined ? -1 : install.stage
    readonly property bool remote: install.remote === true
    readonly property var runtime: agentHost.providerRuntime || {}
    readonly property string command: install.command || ""
    readonly property bool typable: ["install", "outdated", "notfound", "detected", "damaged", "unstartable"].indexOf(phase) >= 0
                                    && !remote && command !== ""
    // A CLI that only failed to start this time: Check again comes before installing over it.
    readonly property bool checkFirst: phase === "unstartable"
                                       && (!install.reinstall || command === "")
    readonly property int badgeTone: install.tone === "success" ? FaifoTheme.BadgeTone.Success
        : install.tone === "accent" ? FaifoTheme.BadgeTone.Accent
        : install.tone === "danger" ? FaifoTheme.BadgeTone.Danger : FaifoTheme.BadgeTone.Warning
    // Check again always ends in an answer: the card's note, or why it could not check.
    property bool checking: false
    property string failure: ""
    readonly property color onAccent: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom,
        FaifoTheme.ButtonVariant.Primary, FaifoTheme.ControlSize.Small, false, false, true, false).text

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function type(command) {
        failure = ""
        agentHost.typeInstallCommand(provider, command)
    }
    function check() {
        failure = ""
        checking = true
        agentHost.checkInstall(provider)
    }
    onProviderChanged: {
        checking = false
        failure = ""
    }
    Connections {
        target: agentHost
        function onProviderChecked(ok, error) {
            if (!card.checking)
                return
            card.checking = false
            card.failure = ok ? "" : qsTr("Couldn't check: %1").arg(error)
        }
    }

    implicitHeight: column.implicitHeight + (inDialog ? 0 : px(28))
                    + (actions.visible ? actions.implicitHeight + px(10) : 0)
    readonly property real fittedHeight: maximumHeight > 0 ? Math.min(implicitHeight, maximumHeight)
                                                           : implicitHeight
    height: fittedHeight
    radius: px(8)
    color: inDialog ? "transparent" : FaifoTheme.t.panelBg
    border.width: inDialog ? 0 : 1
    border.color: phase === "waiting" || phase === "detected" ? FaifoTheme.t.accent : FaifoTheme.t.panelBorder
    Accessible.role: Accessible.Grouping
    Accessible.name: title.text

    component Body: Text {
        width: parent.width
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
        color: FaifoTheme.t.textSecondary
        font.family: FaifoTheme.fontFamily
        font.pixelSize: card.px(13)
    }

    Flickable {
        id: content
        x: card.inDialog ? 0 : card.px(16)
        y: card.inDialog ? 0 : card.px(14)
        width: card.width - 2 * x
        height: card.height - (card.inDialog ? 0 : card.px(28))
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
            id: heading
            width: parent.width
            readonly property bool stacked: another.visible
                && width - badge.width - hide.width - another.width < card.px(220)
            height: stacked ? title.height + another.height
                            : Math.max(title.implicitHeight, badge.height, another.visible ? another.height : 0)
            // Beside the title, not under the buttons: a short window has no row to spare.
            Kit.FaifoButton {
                id: another
                objectName: "agentInstallChooseAnother"
                visible: card.phase !== "none" && card.phase !== "ready" && !card.inDialog
                x: heading.stacked ? 0 : badge.x - width - card.px(8)
                y: heading.stacked ? title.height : title.y + (title.height - height) / 2
                text: qsTr("Choose another agent")
                variant: FaifoTheme.ButtonVariant.Ghost
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: card.shell.chooseAgent()
            }
            Text {
                id: title
                objectName: "agentInstallTitle"
                textFormat: Text.PlainText
                y: heading.stacked ? 0 : (heading.height - height) / 2
                width: parent.width - (badge.visible ? badge.width + card.px(10) : 0)
                       - (hide.visible ? hide.width + card.px(8) : 0)
                       - (another.visible && !heading.stacked ? another.width + card.px(8) : 0)
                wrapMode: Text.Wrap
                text: card.phase === "none" ? qsTr("Choose an agent to start") : card.install.title || ""
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(15)
                font.weight: Font.Medium
            }
            Kit.FaifoBadge {
                id: badge
                visible: card.phase !== "none"
                anchors.right: hide.visible ? hide.left : parent.right
                anchors.rightMargin: hide.visible ? card.px(8) : 0
                anchors.verticalCenter: title.verticalCenter
                text: card.install.badge || ""
                tone: card.badgeTone
            }
            Kit.FaifoIconButton {
                id: hide
                objectName: "agentInstallHide"
                visible: !card.inDialog
                anchors.right: parent.right
                anchors.verticalCenter: title.verticalCenter
                iconName: "close"
                controlSize: FaifoTheme.ControlSize.Small
                Accessible.name: qsTr("Hide setup steps")
                onClicked: card.hideRequested()
            }
        }

        // Where the user is: install, press Return, sign in.
        Flow {
            visible: card.stage >= 0 && card.stage < 3
            width: parent.width
            spacing: card.px(14)
            Repeater {
                model: [qsTr("Type command"), qsTr("Press Return"), qsTr("Sign in")]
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
                        Kit.FaifoIcon {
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

        Body {
            objectName: "agentInstallBody"
            text: card.phase === "none"
                  ? qsTr("FaifoCode runs agents you install yourself. You need the agent's account; most also need Node.js.")
                  : card.install.body || ""
        }

        // No agent yet: pick one. Each row says what it needs.
        Column {
            visible: card.phase === "none"
            width: parent.width
            spacing: card.px(6)
            Repeater {
                model: card.phase === "none"
                       ? agentHost.installAgents().filter(entry => (card.runtime.providers || {})[entry.provider] !== undefined)
                       : []
                Rectangle {
                    id: choice
                    required property var modelData
                    readonly property bool usable: !(card.runtime.setups || {})[modelData.provider]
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
                            text: choice.modelData.name + " · " + choice.modelData.vendor
                        }
                        Body {
                            font.pixelSize: card.px(12)
                            text: choice.modelData.needs
                        }
                    }
                    Kit.FaifoButton {
                        id: pick
                        objectName: "agentInstallPick-" + choice.modelData.provider
                        anchors.right: parent.right
                        anchors.rightMargin: card.px(8)
                        anchors.verticalCenter: parent.verticalCenter
                        text: choice.usable ? qsTr("Use") : qsTr("Set up")
                        controlSize: FaifoTheme.ControlSize.Small
                        Accessible.name: qsTr("%1 %2").arg(text).arg(choice.modelData.name)
                        onClicked: card.shell.setUpAgent(choice.modelData.provider)
                    }
                }
            }
        }

        // Whose software this is and their terms, before any command.
        Flow {
            objectName: "agentInstallTerms"
            visible: ["install", "outdated", "newer", "node", "notfound", "damaged", "unstartable"].indexOf(card.phase) >= 0
            width: parent.width
            spacing: card.px(4)
            Text {
                height: card.px(28)
                verticalAlignment: Text.AlignVCenter
                textFormat: Text.PlainText
                text: qsTr("From %1 · terms:").arg(card.install.vendor || "")
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(12)
            }
            Repeater {
                model: card.install.terms || []
                Kit.FaifoButton {
                    required property var modelData
                    objectName: "agentInstallTerm"
                    text: modelData.label
                    iconName: "arrow-up-right"
                    variant: FaifoTheme.ButtonVariant.Ghost
                    controlSize: FaifoTheme.ControlSize.Small
                    Accessible.description: qsTr("Opens %1 in your browser").arg(modelData.url)
                    onClicked: Qt.openUrlExternally(modelData.url)
                }
            }
        }

        Kit.FaifoCodeBlock {
            objectName: "agentInstallCommand"
            visible: ["install", "outdated", "newer", "notfound", "detected", "damaged", "unstartable"].indexOf(card.phase) >= 0
                     && card.command !== ""
            width: parent.width
            code: card.command
            language: "shell"
        }

        Body {
            visible: card.remote && card.command !== ""
            text: qsTr("Run it in a terminal on the Linux machine.")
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
                    text: "$ " + card.command + "▏"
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
                        text: qsTr("Return ⏎")
                        color: card.onAccent
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: card.px(15)
                        font.weight: Font.DemiBold
                    }
                }
                Text {
                    height: Math.max(card.px(32), implicitHeight)
                    width: Math.min(implicitWidth, press.width)
                    verticalAlignment: Text.AlignVCenter
                    wrapMode: Text.Wrap
                    text: qsTr("Click in the Terminal, then press this key")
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
            Kit.FaifoActivityIndicator { anchors.verticalCenter: parent.verticalCenter }
            Text {
                text: qsTr("FaifoCode notices when it's installed and moves to sign in.")
                width: Math.min(implicitWidth, column.width - card.px(40))
                wrapMode: Text.Wrap
                color: FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(12)
            }
        }

        Body {
            objectName: "agentInstallNote"
            visible: text !== ""
            text: card.checking ? qsTr("Checking…") : card.failure || card.install.note || ""
            color: card.checking ? FaifoTheme.t.textSecondary : FaifoTheme.t.danger
        }

    }
    }

    Column {
        id: actions
        visible: card.phase !== "none" && card.phase !== "ready"
        x: content.x
        anchors.bottom: parent.bottom
        anchors.bottomMargin: card.inDialog ? 0 : card.px(14)
        width: content.width
        spacing: card.px(10)

        // The one next step, and beside "Type in Terminal" what it does.
        Flow {
            visible: card.typable
            width: parent.width
            spacing: card.px(10)
            Kit.FaifoButton {
                id: typeButton
                objectName: "agentInstallType"
                text: qsTr("Type in Terminal")
                iconName: "terminal"
                variant: card.checkFirst ? FaifoTheme.ButtonVariant.Secondary
                                         : FaifoTheme.ButtonVariant.Primary
                Accessible.description: qsTr("Opens a terminal with the command typed; press Return to run it. FaifoCode never presses Return.")
                onClicked: card.type(card.command)
            }
            Text {
                visible: typeButton.visible
                height: Math.max(typeButton.height, implicitHeight)
                width: Math.min(implicitWidth, actions.width)
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.Wrap
                text: qsTr("FaifoCode types it. <b>You press Return</b> to run it.")
                textFormat: Text.StyledText
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(13)
            }
        }
        Flow {
            visible: card.phase !== "install" && card.phase !== "detected" && card.phase !== "damaged"
                     || card.remote
            width: parent.width
            spacing: card.px(8)
            Kit.FaifoButton {
                objectName: "agentInstallGetNode"
                visible: card.phase === "node"
                text: qsTr("Get Node.js")
                iconName: "arrow-up-right"
                variant: FaifoTheme.ButtonVariant.Primary
                onClicked: Qt.openUrlExternally("https://nodejs.org/en/download")
            }
            Kit.FaifoButton {
                objectName: "agentInstallKeep"
                visible: card.phase === "newer"
                text: qsTr("Keep using %1").arg(card.install.version || "")
                variant: FaifoTheme.ButtonVariant.Primary
                onClicked: agentHost.dismissInstall(card.provider)
            }
            Kit.FaifoButton {
                objectName: "agentInstallTested"
                visible: card.phase === "newer" && !card.install.latestOnly && !card.remote
                         && !!card.install.installCommand
                text: qsTr("Type %1 install in Terminal").arg(card.install.tested || "")
                iconName: "terminal"
                onClicked: card.type(card.install.installCommand)
            }
            Kit.FaifoButton {
                objectName: "agentInstallTypeAgain"
                visible: card.phase === "waiting"
                text: qsTr("Type it again")
                iconName: "terminal"
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: card.type(card.command)
            }
            Kit.FaifoButton {
                objectName: "agentInstallCheck"
                visible: ["waiting", "notfound", "node", "outdated", "unstartable"].indexOf(card.phase) >= 0
                         || card.remote
                text: qsTr("Check again")
                variant: card.checkFirst ? FaifoTheme.ButtonVariant.Primary
                                         : FaifoTheme.ButtonVariant.Ghost
                controlSize: FaifoTheme.ControlSize.Small
                enabled: !card.checking
                onClicked: card.check()
            }
        }
    }
}
