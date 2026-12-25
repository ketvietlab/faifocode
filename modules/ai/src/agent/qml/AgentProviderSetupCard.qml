import Faifo
import QtQuick
import Faifo as Kit

// The guide for a provider that cannot work (#170, ADR 0110; mockups/qt ProviderSetupCard):
// what happened in plain words, the provider's own message, numbered steps with the exact
// commands, then one primary action. Above the composer it says why the provider cannot start
// a turn; in the transcript it closes the turn the provider ended. `setup` is a
// provider_setup::guide map.
//
// A command is copied, or typed into a terminal beside the conversation for the user to run
// with Return; FaifoCode never runs it. Check again asks the daemon to probe again and always
// ends in an answer: the guide's `still` text while the problem is reported, what could not be
// checked, or, on a failed turn with nothing reported any more, Retry. That is not a proof of
// a sign-in (Claude only confirms one by running a turn), and the card never says it is.
Rectangle {
    id: card
    objectName: "agentProviderSetupCard"

    required property var shell
    required property var setup
    // Above the composer: a Hide button; the model button opens the guide again.
    property bool canHide: false
    // In the transcript: the failed row, for Retry.
    property string messageKey: ""
    // Inside the guide dialog (Model & context → Show setup steps), which carries the title and
    // the frame: no turn steps, and the primary action checks again unless it opens a page.
    property bool inDialog: false
    signal hideRequested()

    readonly property bool danger: guide.tone === "danger"
    readonly property string setupId: setup.id || ""
    readonly property string providerId: setup.provider || ""
    // idle | checking | still (the check found a problem) | checked (it found none) |
    // failed (it could not tell) | settled (a retried turn was sent)
    property string phase: "idle"
    property string failure: ""
    // A check has had an answer; a later one that is waiting or fails does not undo it.
    property bool answered: false
    readonly property bool turnCard: messageKey !== ""
    // Retry sends the failed turn's message again; a turn that cannot be resent checks again.
    readonly property bool retryable: turnCard && !!shell.retryableFailure && shell.retryableFailure.key === messageKey
    // What the daemon reports for the provider now; a turn's `setup` is what that turn said.
    readonly property var current: ((agentHost.providerRuntime || {}).setups || {})[setup.provider] || null
    // A check's answer, kept true to what the daemon reports after it.
    readonly property string outcome: phase !== "still" && phase !== "checked" ? phase : current ? "still" : "checked"
    readonly property bool cleared: turnCard && outcome === "checked"
    // A check can find another problem than the one the turn reported. The card then shows that
    // one's guide, so its words, steps and actions fix what is wrong now.
    readonly property bool superseded: answered && phase !== "settled" && !!current && current.id !== setupId
    readonly property var guide: superseded ? current : setup
    readonly property bool signInGuide: setupId === "signed-out" || setupId === "claude-signed-out"

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function act(action) {
        if (!action) {
            phase = "checking"
            checkTimeout.restart()
            if (!turnCard && !inDialog)
                shell.composerCheck = setup.provider
            agentHost.recheckProviders()
        } else if (action === "retry") {
            phase = "settled"
            shell.retryFailedTurn(messageKey)
        } else if (action.startsWith("settings/")) {
            agentHost.requestSettings(action.slice(9))
        } else if (action === "model" || action.startsWith("switch:")) {
            shell.openModelPicker()
        } else if (action === "limits") {
            if (!shell.limitsPopover.visible)
                shell.limitsPopover.toggleFromAnchor()
        } else if (action.startsWith("new:")) {
            agentHost.requestNewSession()
        }
    }

    function couldNotCheck(text) {
        checkTimeout.stop()
        failure = text
        phase = "failed"
    }

    // Another agent's card starts fresh: the dialog and the composer keep one card for both.
    onProviderIdChanged: {
        checkTimeout.stop()
        phase = "idle"
        failure = ""
        answered = false
    }

    // The newest Check again ended. An answer also reaches a turn's card that offers the same
    // check, whichever card asked; a failure is only for the card that is waiting.
    Connections {
        target: agentHost
        function onProviderChecked(ok, error) {
            const offersCheck = card.turnCard && !card.setup.primaryAction
            if (card.phase === "settled" || (card.phase === "idle" && !offersCheck))
                return
            const listed = Object.prototype.hasOwnProperty.call((agentHost.providerRuntime || {}).providers || {}, card.setup.provider)
            if (ok && listed) {
                checkTimeout.stop()
                card.answered = true
                card.phase = card.current ? "still" : "checked"
            } else if (card.phase === "checking") {
                card.couldNotCheck("Couldn't check: " + (ok ? "FaifoEngine didn't report " + card.setup.name + "." : error))
            }
        }
    }
    // A later answer still counts.
    Timer {
        id: checkTimeout
        objectName: "agentProviderSetupTimeout"
        interval: 15000
        onTriggered: card.couldNotCheck("Couldn't check yet: FaifoEngine hasn't answered.")
    }

    implicitHeight: column.implicitHeight + (inDialog ? 0 : px(28))
    radius: px(8)
    color: inDialog ? "transparent" : FaifoTheme.t.panelBg
    border.width: inDialog ? 0 : 1
    border.color: phase === "settled" || cleared ? FaifoTheme.t.panelBorder
                : danger ? FaifoTheme.t.dangerBorder : FaifoTheme.t.warningBorder
    Accessible.role: Accessible.Grouping
    Accessible.name: title.text

    Column {
        id: column
        x: card.inDialog ? 0 : card.px(16)
        y: card.inDialog ? 0 : card.px(14)
        width: parent.width - 2 * x
        spacing: card.px(12)

        Row {
            visible: !card.inDialog
            width: parent.width
            spacing: card.px(10)
            Kit.FaifoIcon {
                id: icon
                anchors.verticalCenter: parent.verticalCenter
                box: card.px(16)
                name: card.phase === "settled" ? "success" : card.cleared ? "refresh" : card.danger ? "error" : "warning"
                color: card.phase === "settled" ? FaifoTheme.t.success : card.cleared ? FaifoTheme.t.textSecondary
                     : card.danger ? FaifoTheme.t.danger : FaifoTheme.t.warning
            }
            Text {
                id: title
                objectName: "agentProviderSetupTitle"
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, parent.width - icon.width - badge.width - 2 * parent.spacing
                                               - (hide.visible ? hide.width + parent.spacing : 0))
                elide: Text.ElideRight
                text: card.phase === "settled" ? card.setup.name + " is working on your message again"
                    : card.cleared ? "Ready to try again" : card.guide.title || ""
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(14)
                font.weight: Font.Medium
            }
            Kit.FaifoBadge {
                id: badge
                visible: card.phase !== "settled" && !card.cleared
                anchors.verticalCenter: parent.verticalCenter
                text: card.guide.badge || ""
                tone: card.danger ? FaifoTheme.BadgeTone.Danger : FaifoTheme.BadgeTone.Warning
            }
        }

        // Once a retried turn is on its way, only the record of what failed stays.
        Text {
            objectName: "agentProviderSetupReason"
            width: parent.width
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            readonly property string clearedText:
                (card.signInGuide ? "Checked: no sign-in problem is reported now."
                                  : "Checked: no problem is reported for " + card.setup.name + " now.")
                + (card.signInGuide && card.setup.provider === "claude"
                       ? " Claude confirms the sign-in only when it runs a turn." : "")
                + (card.retryable ? "" : " Send your message again from the composer.")
            text: card.phase === "settled" ? "This turn ended with: " + card.setup.title + "."
                : card.cleared ? clearedText
                : card.inDialog && card.guide.summary ? card.guide.summary : card.guide.reason || ""
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: card.px(13)
        }

        // The provider's own words, so a search or a support request finds the same text.
        Row {
            visible: !!card.guide.error && card.phase !== "settled" && !card.cleared
            width: parent.width
            spacing: card.px(8)
            Text {
                id: said
                text: (card.guide.source || card.guide.name) + " said"
                color: FaifoTheme.t.textMuted
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(12)
            }
            Text {
                objectName: "agentProviderSetupError"
                width: parent.width - said.width - parent.spacing
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                text: card.guide.error || ""
                color: FaifoTheme.t.textSecondary
                font.family: FaifoTheme.monoFontFamily
                font.pixelSize: card.px(12)
            }
        }

        Column {
            visible: card.phase !== "settled" && !card.cleared
            width: parent.width
            spacing: card.px(10)
            Repeater {
                // Retry and the like belong to a turn; above the composer there is none yet.
                model: (card.guide.steps || []).filter(entry => card.turnCard || !entry.turn)
                Row {
                    id: stepRow
                    required property var modelData
                    required property int index
                    width: parent.width
                    spacing: card.px(10)
                    Rectangle {
                        width: card.px(20)
                        height: width
                        radius: width / 2
                        color: FaifoTheme.t.panelBgSubtle
                        border.color: FaifoTheme.t.panelBorder
                        Text {
                            anchors.centerIn: parent
                            text: stepRow.index + 1
                            color: FaifoTheme.t.textSecondary
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: card.px(12)
                            font.weight: Font.Medium
                        }
                    }
                    Column {
                        width: parent.width - card.px(20) - parent.spacing
                        spacing: card.px(2)
                        Text {
                            objectName: "agentProviderSetupStep"
                            width: parent.width
                            topPadding: card.px(1)
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                            text: stepRow.modelData.text
                            color: FaifoTheme.t.textMain
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: card.px(13)
                        }
                        Kit.FaifoCodeBlock {
                            objectName: "agentProviderSetupCommand"
                            visible: !!stepRow.modelData.command
                            width: parent.width
                            code: stepRow.modelData.command || ""
                            language: "shell"
                        }
                        Kit.FaifoButton {
                            objectName: "agentProviderSetupTypeInTerminal"
                            visible: !!stepRow.modelData.command
                            text: "Type in Terminal"
                            iconName: "terminal"
                            variant: FaifoTheme.ButtonVariant.Ghost
                            controlSize: FaifoTheme.ControlSize.Small
                            Accessible.description: "Opens a terminal beside the conversation with the command typed; press Return to run it"
                            onClicked: agentHost.typeInTerminal(stepRow.modelData.command)
                        }
                    }
                }
            }
        }

        Text {
            objectName: "agentProviderSetupStill"
            visible: card.outcome === "still"
            width: parent.width
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            text: {
                const next = primaryButton.setupAction === "" ? ", then check again." : "."
                if (card.superseded)
                    return "Checked just now. This turn ended with: " + card.setup.title
                        + ". Follow the steps above for what is reported now" + next
                return card.setup.still
                    || "Checked just now. Still reported: " + card.current.title + ". Follow the steps above" + next
            }
            color: FaifoTheme.t.danger
            font.family: FaifoTheme.fontFamily
            font.pixelSize: card.px(13)
        }

        Text {
            objectName: "agentProviderSetupFailure"
            visible: card.phase === "failed"
            width: parent.width
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            text: card.failure
            color: FaifoTheme.t.danger
            font.family: FaifoTheme.fontFamily
            font.pixelSize: card.px(13)
        }

        Row {
            visible: card.phase !== "settled"
            spacing: card.px(10)
            Kit.FaifoButton {
                id: primaryButton
                objectName: "agentProviderSetupPrimary"
                visible: !card.cleared || card.retryable
                // Retry needs the failed turn; without one the card checks again.
                readonly property string setupAction: {
                    if (card.cleared)
                        return "retry"
                    const action = card.guide.primaryAction || ""
                    if (card.inDialog)
                        return action.startsWith("settings/") && action !== "settings/providers" ? action : ""
                    return action === "retry" && !card.retryable ? "" : action
                }
                text: card.phase === "checking" ? (setupAction === "" ? "Checking…" : "Retrying…")
                    : setupAction === "" ? "Check again" : card.cleared ? "Retry" : card.guide.primary || "Check again"
                variant: FaifoTheme.ButtonVariant.Primary
                enabled: card.phase !== "checking"
                onClicked: card.act(setupAction)
            }
            Kit.FaifoActivityIndicator {
                visible: card.phase === "checking"
                anchors.verticalCenter: parent.verticalCenter
            }
            Kit.FaifoButton {
                objectName: "agentProviderSetupSecondary"
                visible: !!card.guide.secondary && !card.inDialog && !card.cleared
                         && (card.retryable || card.guide.secondaryAction !== "retry")
                text: card.guide.secondary || ""
                variant: FaifoTheme.ButtonVariant.Ghost
                enabled: card.phase !== "checking"
                onClicked: card.act(card.guide.secondaryAction)
            }
        }
    }

    // Hide, top right; the model button opens the guide again.
    Kit.FaifoIconButton {
        id: hide
        objectName: "agentProviderSetupHide"
        visible: card.canHide
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: card.px(8)
        anchors.rightMargin: card.px(8)
        iconName: "close"
        controlSize: FaifoTheme.ControlSize.Small
        Accessible.name: "Hide setup steps"
        onClicked: card.hideRequested()
    }
}
