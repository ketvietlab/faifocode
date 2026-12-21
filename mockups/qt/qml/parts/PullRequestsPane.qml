// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import FaifoCodeMock

Basic.ScrollView {
    id: pane
    objectName: "pullRequestsPane"

    required property string scope
    required property string teamId
    required property string conversationNumber
    // The app window, for the watch under each pull request (workflows/PrWatchModel).
    required property var window
    readonly property var flows: window.flows
    // Merged while it was watched: it stays listed, with the way to its worktree.
    readonly property string mergedNow: Object.values(flows.watch.watches).filter(w => w.state === "Merged").map(w => w.number).join(",")
    readonly property bool compactGitHubAction: availableWidth < px(260)
    property bool showAll: false
    property string resumedConversation: ""
    readonly property bool interrupted: !teamId && resumedConversation !== conversationNumber
                                        && Fixtures.pullRequestsInterrupted.includes(conversationNumber)
    readonly property var requests: {
        const seen = new Set()
        const mergedNow = pane.mergedNow
        return Fixtures.pullRequestsFor(teamId, conversationNumber).filter(request => {
            const key = request.repo.toLowerCase() + "#" + request.number
            if (seen.has(key))
                return false
            seen.add(key)
            return showAll || request.state === "Open"
        }).map(request => mergedNow.split(",").includes(String(request.number))
                          ? Object.assign({}, request, { state: "Merged", draft: false }) : request)
    }
    onScopeChanged: showAll = false
    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    padding: px(16)
    contentWidth: availableWidth
    contentHeight: body.implicitHeight
    clip: true

    ColumnLayout {
        id: body
        width: pane.availableWidth
        spacing: pane.px(12)

        Text {
            Layout.fillWidth: true
            text: pane.scope
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            font.family: FaifoTheme.fontFamily
            font.pixelSize: pane.px(14)
            font.weight: Font.DemiBold
            color: FaifoTheme.t.textMain
            Accessible.role: Accessible.Heading
        }

        FaifoSegmentedControl {
            objectName: "pullRequestFilter"
            Accessible.name: "Filter pull requests"
            options: ["Open", "All"]
            currentIndex: pane.showAll ? 1 : 0
            onActivated: index => pane.showAll = index === 1
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: pane.interrupted
            spacing: pane.px(4)
            Text {
                Layout.fillWidth: true
                text: "Updates paused. Showing the last known status."
                wrapMode: Text.Wrap
                color: FaifoTheme.t.warning
                font.family: FaifoTheme.fontFamily
                font.pixelSize: pane.px(13)
                Accessible.role: Accessible.AlertMessage
            }
            FaifoButton {
                objectName: "retryPullRequests"
                text: "Retry"
                variant: FaifoTheme.ButtonVariant.Ghost
                onClicked: pane.resumedConversation = pane.conversationNumber
            }
        }

        FaifoEmptyState {
            objectName: "emptyPullRequests"
            Layout.fillWidth: true
            Layout.topMargin: pane.px(24)
            visible: !pane.requests.length
            iconName: "pull-request"
            title: pane.showAll ? "No pull requests" : "No open pull requests"
            message: "Pull requests linked to this " + (pane.teamId ? "team" : "conversation") + " appear here."
        }

        Repeater {
            model: pane.requests
            ColumnLayout {
                id: row
                required property var modelData
                Layout.fillWidth: true
                spacing: pane.px(4)
                // With what the watch has seen since.
                readonly property var live: pane.flows.request(modelData)
                readonly property string githubUrl: "https://github.com/" + modelData.repo + "/pull/" + modelData.number
                readonly property string checks: pane.resumedConversation === pane.conversationNumber
                                                 && pane.conversationNumber !== "" ? "Passed" : live.checks

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    Layout.bottomMargin: pane.px(4)
                    color: FaifoTheme.t.panelBorder
                }
                RowLayout {
                    Layout.fillWidth: true
                    objectName: "pullRequestRow" + row.modelData.number
                    spacing: pane.px(12)

                    ColumnLayout {
                        objectName: "pullRequestSummary" + row.modelData.number
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: pane.px(4)

                        Text {
                            objectName: "pullRequestTitle" + row.modelData.number
                            Layout.fillWidth: true
                            text: row.modelData.title
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                            color: FaifoTheme.t.textMain
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: pane.px(14)
                            font.weight: Font.DemiBold
                        }
                        Text {
                            objectName: "pullRequestReference" + row.modelData.number
                            Layout.fillWidth: true
                            text: (pane.teamId ? row.modelData.task + " · " : "") + row.modelData.repo + " #" + row.modelData.number
                            wrapMode: Text.WrapAnywhere
                            textFormat: Text.PlainText
                            color: FaifoTheme.t.textSecondary
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: pane.px(12)
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: pane.px(6)
                            FaifoBadge {
                                objectName: "pullRequestState" + row.modelData.number
                                text: row.live.draft ? "Draft" : row.live.state
                                tone: row.live.draft ? FaifoTheme.BadgeTone.Neutral
                                    : row.live.state === "Merged" ? FaifoTheme.BadgeTone.Accent : FaifoTheme.BadgeTone.Success
                            }
                            FaifoBadge {
                                objectName: "pullRequestChecks" + row.modelData.number
                                text: "CI: " + row.checks
                                tone: row.checks === "Failed" ? FaifoTheme.BadgeTone.Danger
                                    : row.checks === "Running" ? FaifoTheme.BadgeTone.Info : FaifoTheme.BadgeTone.Success
                            }
                        }
                    }
                    FaifoButton {
                        id: githubButton
                        readonly property string actionLabel: "Open on GitHub"
                        objectName: "pullRequestGitHub" + row.modelData.number
                        text: pane.compactGitHubAction ? "" : actionLabel
                        iconName: "arrow-up-right"
                        variant: FaifoTheme.ButtonVariant.Ghost
                        Accessible.name: actionLabel + " · #" + row.modelData.number
                        FaifoToolTip {
                            text: githubButton.actionLabel
                            visible: pane.compactGitHubAction && (githubButton.hovered || githubButton.visualFocus)
                        }
                        onClicked: {
                            github.destination = row.githubUrl
                            github.open()
                        }
                    }
                }
                PrWatchCard {
                    visible: !!entry && (row.live.state === "Open" || status === "merged")
                    Layout.fillWidth: true
                    Layout.topMargin: pane.px(6)
                    Layout.bottomMargin: pane.px(6)
                    watch: pane.flows.watch
                    number: row.modelData.number
                    onAgentRequested: number => pane.window.navigator.openAgent(number)
                    onWorktreesRequested: pane.window.navigator.openWorktrees()
                }
            }
        }
    }

    FaifoDialog {
        id: github
        objectName: "pullRequestGitHubPreview"
        property string destination: ""
        title: "Open on GitHub"
        Text {
            Layout.fillWidth: true
            text: github.destination + "\n\nThis mock previews the link."
            wrapMode: Text.WrapAnywhere
            font.family: FaifoTheme.fontFamily
            font.pixelSize: pane.px(13)
            color: FaifoTheme.t.textMain
        }
        actions: [FaifoButton { text: "Close"; onClicked: github.reject() }]
    }
}
