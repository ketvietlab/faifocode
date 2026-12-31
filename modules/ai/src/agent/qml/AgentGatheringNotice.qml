// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo as Kit

// Above an idle leader's composer while its next turn is held for more of its team's updates
// (ADR 2026-12-30): how many wait and when it reads them, so that a quiet leader does not look
// stuck. The composer stays usable: a message takes what waits along.
Kit.FaifoBanner {
    id: notice
    objectName: "agentGatheringNotice"

    required property var member
    readonly property var gathering: member.gathering || ({})
    readonly property int count: Number(gathering.count) || 0
    readonly property bool available: count > 0
    property double now: Date.now()
    // In steps of ten seconds: a number that moves every second draws the eye for nothing.
    readonly property int secondsLeft: Math.ceil((Number(gathering.due_at) - now) / 10000) * 10
    readonly property string when: {
        if (secondsLeft <= 0)
            return qsTr("in a moment");
        // No update is held for longer than 15 minutes: the engine's clock is another one.
        if (!(secondsLeft <= 16 * 60))
            return qsTr("soon");
        const minutes = Math.floor(secondsLeft / 60);
        const seconds = secondsLeft % 60;
        if (minutes === 0)
            return qsTr("in about %1 s").arg(seconds);
        return seconds === 0 ? qsTr("in about %1 min").arg(minutes)
                             : qsTr("in about %1 min %2 s").arg(minutes).arg(seconds);
    }

    tone: Kit.FaifoTheme.BannerTone.Info
    title: count === 1 ? qsTr("The leader is gathering updates: 1 so far")
                       : qsTr("The leader is gathering updates: %1 so far").arg(count)
    message: qsTr("It reads them together %1. A message from you starts it at once.").arg(when)
    actionText: qsTr("Settings")
    Accessible.description: message

    onActionTriggered: agentHost.requestLeaderUpdates(String(member.team_id))

    onGatheringChanged: now = Date.now()
    onVisibleChanged: now = Date.now()

    Timer {
        interval: 1000
        repeat: true
        running: notice.visible
        onTriggered: notice.now = Date.now()
    }
}
