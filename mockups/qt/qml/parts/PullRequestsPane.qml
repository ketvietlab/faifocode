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
    // The app window, for the current state of each request (workflows/PrStatusModel).
    required property var window
    readonly property bool compactGitHubAction: availableWidth < px(260)
    property bool showAll: false
    property string resumedConversation: ""
    readonly property bool interrupted: !teamId && resumedConversation !== conversationNumber
                                        && Fixtures.pullRequestsInterrupted.includes(conversationNumber)
    readonly property var requests: {
        const seen = new Set()
        return pane.window.flows.requestsFor(Fixtures.pullRequests, teamId, pane.window.repository, conversationNumber).filter(request => {
            const key = request.repo.toLowerCase() + "#" + request.number
            if (seen.has(key))
                return false
            seen.add(key)
            return showAll || request.state === "Open"
        })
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
                readonly property string githubUrl: "https://github.com/" + modelData.repo + "/pull/" + modelData.number
                readonly property string checks: pane.resumedConversation === pane.conversationNumber
                                                 && pane.conversationNumber !== "" ? "Passed" : modelData.checks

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
                                text: row.modelData.draft ? "Draft" : row.modelData.state
                                tone: row.modelData.draft ? FaifoTheme.BadgeTone.Neutral
                                    : row.modelData.state === "Merged" ? FaifoTheme.BadgeTone.Accent : FaifoTheme.BadgeTone.Success
                            }
                            FaifoBadge {
                                objectName: "pullRequestChecks" + row.modelData.number
                                text: "CI: " + row.checks
                                tone: row.checks === "Failed" ? FaifoTheme.BadgeTone.Danger
                                    : row.checks === "Running" ? FaifoTheme.BadgeTone.Info : FaifoTheme.BadgeTone.Success
                            }
                        }
                        FaifoButton {
                            objectName: "pullRequestDiff" + row.modelData.number
                            text: "View diff"
                            iconName: "compare"
                            controlSize: FaifoTheme.ControlSize.Small
                            Accessible.name: "View diff · #" + row.modelData.number
                            onClicked: pane.window.navigator.openRequestDiff(row.modelData.number, pane.teamId !== "")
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
