// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// Offline fixture. This sends no messages outside the mock.
Column {
    id: root
    objectName: "decisionReplyFixture"
    required property string fixture
    property string response: ""
    property string status: "open"
    readonly property bool available: status === "open" || status === "error"
    readonly property string allowLabel: fixture === "long" ? "Allow both merges into integration" : "Allow both merges"
    readonly property string allow: "You may merge #41 and #42 into integration in Cinder Trail."
    readonly property string decline: "Do not merge #41 or #42 into integration in Cinder Trail."
    signal answered(string text)
    spacing: FaifoTheme.px(12, FaifoTheme.zoom)

    function reset() {
        sendTimer.stop()
        response = ({ answered: allow, declined: decline, custom: "Merge #41 only. Leave #42 open." })[fixture] || ""
        status = response ? "answered"
                          : ["pending", "error", "expired"].includes(fixture) ? fixture : "open"
    }
    onFixtureChanged: reset()
    Component.onCompleted: reset()
    function submit(text) {
        if (!available || !text.trim())
            return
        response = text
        status = "pending"
        sendTimer.restart()
    }

    Timer {
        id: sendTimer
        interval: 500
        onTriggered: { root.status = "answered"; root.answered(root.response) }
    }

    Text {
        width: parent.width
        text: qsTr("Both checks passed. May I merge the two pull requests?")
        wrapMode: Text.Wrap
        color: FaifoTheme.t.textMain
        font.family: FaifoTheme.fontFamily
        font.pixelSize: FaifoTheme.px(14, FaifoTheme.zoom)
    }

    FaifoQuestionCard {
        width: parent.width
        label: qsTr("Reply requested")
        question: root.fixture === "long"
            ? "Cinder Trail · Merge #41 (offline trail restoration) and #42 (keyboard navigation for the trail picker) into integration. Leave release/1.4 unchanged."
            : "Cinder Trail · Merge #41 and #42 into integration?"

        Flow {
            width: parent.width
            spacing: FaifoTheme.px(8, FaifoTheme.zoom)
            FaifoButton {
                objectName: "decisionAllow"
                text: root.allowLabel
                activeFocusOnTab: true
                controlSize: FaifoTheme.ControlSize.Small
                enabled: root.available
                onClicked: root.submit(root.allow)
            }
            FaifoButton {
                objectName: "decisionDecline"
                text: qsTr("Decline")
                activeFocusOnTab: true
                controlSize: FaifoTheme.ControlSize.Small
                enabled: root.available
                onClicked: root.submit(root.decline)
            }
        }

        Text {
            width: parent.width
            wrapMode: Text.Wrap
            text: root.status === "pending" ? qsTr("Sending reply…")
                : root.status === "answered" ? qsTr("Owner replied · 10:42")
                : root.status === "expired" ? qsTr("This request is no longer active.")
                : root.status === "error" ? qsTr("Reply not sent. Choose an action to retry or type a reply.")
                : qsTr("Choose a reply or write your own below.")
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.px(12, FaifoTheme.zoom)
        }
    }

    FaifoUserMessage {
        width: parent.width
        visible: root.status === "answered"
        text: root.response
    }
}
