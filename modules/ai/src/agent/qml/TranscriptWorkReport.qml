import Faifo
import QtQuick
import Faifo as Kit

// ADR 0106: the conversation's work report as the turn ended it (mock TurnReportCard). The
// agent reports items through work_report and the daemon merges them by key. This card groups
// them and computes every count, the progress and the state, so the numbers always match the
// items. `report` is the daemon ledger: { title, turn, items: [{ key, group, title, status,
// evidence, remaining, next: { action, owner }, verified, created_turn, updated_turn,
// closed_turn, replaced_by }] }. An item another one replaced is a duplicate: never shown or
// counted. Request-scoped snapshots hide earlier completions; legacy audit snapshots
// retain their original display and fold older completions.
Rectangle {
    id: card

    property var report: ({})
    // In the transcript the footer opens the details pane's Report tab.
    signal openRequested()
    // The details pane shows the current request projection without a frame of its own.
    property bool ledger: false
    // Item completion is not proof that the provider turn succeeded.
    property string terminalStatus: ""
    // Compatibility display state; the live transcript uses AgentRunStatus, not this card.
    property bool running: false
    property string activity
    property bool animate: running
    property string openItem
    property bool showClosed: true
    readonly property var items: report && report.items ? report.items.filter(item => {
        if (item.replaced_by) return false
        const closed = item.status === "done" || item.status === "cancelled"
        return !closed || report.request_id === undefined || item.closed_request === report.request_id
    }) : []
    readonly property int turn: report && report.turn ? report.turn : 0
    readonly property var groups: {
        const order = []
        // Group names are free text; a plain {} would find "constructor" or "toString" on
        // its prototype.
        const byTitle = Object.create(null)
        for (const item of items) {
            const title = item.group || "Work"
            if (!byTitle[title]) {
                byTitle[title] = { title: title, items: [] }
                order.push(byTitle[title])
            }
            byTitle[title].items.push(item)
        }
        return order
    }
    // Groups with new, changed, active or blocked items open; finished groups stay closed.
    property var closedGroups: Object.create(null)
    // Groups whose "Finished earlier" fold the user opened.
    property var openEarlier: Object.create(null)
    // A closed item finished this many turns ago folds away, so a long conversation shows its
    // open and recent work instead of its whole history. An item closed before closed_turn
    // existed dates from when it was added.
    readonly property int earlierTurns: 20
    readonly property int total: counted(items).length
    readonly property int finished: done(items)
    // An open item no call changed for this many turns (work_report::staleTurns): likely
    // forgotten by the agent, so it reads muted and does not make the report need you.
    readonly property int staleTurns: 20
    readonly property bool needsYou: items.some(item => !closed(item) && !stale(item) && item.next && item.next.owner === "user")

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function closed(item) { return item.status === "done" || item.status === "cancelled" }
    function stale(item) { return !closed(item) && turn - (item.updated_turn || 0) >= staleTurns }
    function counted(list) { return list.filter(item => item.status !== "cancelled") }
    function earlier(item) {
        if (!closed(item) || change(item) !== "")
            return false
        const finished = item.closed_turn !== undefined ? item.closed_turn : (item.created_turn || 0)
        return turn - finished >= earlierTurns
    }
    function toggleEarlier(group) {
        const next = Object.assign(Object.create(null), openEarlier)
        next[group.title] = !openEarlier[group.title]
        openEarlier = next
    }
    function done(list) { return counted(list).filter(item => item.status === "done").length }
    function change(item) {
        if (item.created_turn === turn)
            return "new"
        return item.updated_turn === turn ? "updated" : ""
    }
    function owner(name) {
        return name === "user" ? qsTr("You") : name === "agent" ? qsTr("Agent")
            : name ? "@agent/" + name : ""
    }
    function check(name) { return name.charAt(0).toUpperCase() + name.slice(1) }
    function statusIcon(status) {
        return status === "done" ? "success" : status === "active" ? "loading"
            : status === "blocked" ? "error" : status === "cancelled" ? "close" : "clock"
    }
    function statusColor(status) {
        return status === "done" ? FaifoTheme.t.success : status === "active" ? FaifoTheme.t.accentText
            : status === "blocked" ? FaifoTheme.t.danger : FaifoTheme.t.textMuted
    }
    function statusLabel(status) {
        return ({ done: qsTr("Done"), active: qsTr("In progress"), waiting: qsTr("Waiting"),
                  blocked: qsTr("Blocked"), cancelled: qsTr("Cancelled") })[status] || ""
    }
    // A group whose items were all cancelled is cancelled, not waiting.
    function groupStatus(list) {
        const open = counted(list)
        if (open.length === 0)
            return "cancelled"
        if (open.every(item => item.status === "done"))
            return "done"
        if (open.some(item => item.status === "blocked"))
            return "blocked"
        return open.some(item => item.status === "active") ? "active" : "waiting"
    }
    function opensByDefault(list) {
        return list.some(item => change(item) !== "" || item.status === "active" || item.status === "blocked")
    }
    function groupOpen(group) {
        const choice = closedGroups[group.title]
        return choice === undefined ? opensByDefault(group.items) : !choice
    }
    function toggleGroup(group) {
        const next = Object.assign(Object.create(null), closedGroups)
        next[group.title] = groupOpen(group)
        closedGroups = next
    }

    objectName: "transcriptWorkReport"
    implicitHeight: layout.implicitHeight + (ledger ? 0 : px(32))
    radius: ledger ? 0 : px(7)
    color: ledger ? "transparent" : FaifoTheme.t.panelBg
    border.color: ledger ? "transparent" : FaifoTheme.t.panelBorder
    Accessible.role: Accessible.Grouping
    Accessible.name: (report.title || qsTr("Work report")) + ", " + qsTr("%1 of %2 done").arg(finished).arg(total)

    Column {
        id: layout
        x: card.ledger ? 0 : card.px(16)
        y: x
        width: parent.width - 2 * x
        spacing: card.px(12)

        // The report's title and the conversation's state.
        Item {
            width: parent.width
            height: Math.max(titleRow.implicitHeight, badge.implicitHeight)
            Row {
                id: titleRow
                width: parent.width - badge.width - card.px(12)
                anchors.verticalCenter: parent.verticalCenter
                spacing: card.px(8)
                Kit.FaifoIcon { name: "bot"; box: card.px(16); color: FaifoTheme.t.textSecondary; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    width: parent.width - card.px(24)
                    anchors.verticalCenter: parent.verticalCenter
                    text: card.report.title || qsTr("Work report")
                    elide: Text.ElideRight
                    color: FaifoTheme.t.textMain
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: card.px(15)
                    font.weight: Font.DemiBold
                }
            }
            Kit.FaifoBadge {
                id: badge
                objectName: "workReportStatus"
                readonly property bool allDone: card.total > 0 && card.finished === card.total
                readonly property bool failed: card.terminalStatus === "failed"
                readonly property bool stopped: card.terminalStatus === "interrupted" || card.terminalStatus === "stopped"
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: failed ? qsTr("Turn failed") : stopped ? qsTr("Turn stopped")
                    : card.running ? qsTr("Running") : allDone ? qsTr("All done")
                    : card.needsYou ? qsTr("Needs you") : qsTr("Turn %1").arg(card.turn)
                tone: failed || stopped ? FaifoTheme.BadgeTone.Warning
                    : card.running ? FaifoTheme.BadgeTone.Accent
                    : allDone ? FaifoTheme.BadgeTone.Success
                    : card.needsYou ? FaifoTheme.BadgeTone.Warning : FaifoTheme.BadgeTone.Neutral
            }
        }

        // Counted from the items, never from the agent.
        Item {
            width: parent.width
            height: Math.max(bar.implicitHeight, count.implicitHeight)
            Kit.FaifoProgressBar {
                id: bar
                anchors.left: parent.left
                anchors.right: count.left
                anchors.rightMargin: card.px(12)
                anchors.verticalCenter: parent.verticalCenter
                // A fraction: ProgressBar clamps value to `to` when it is set, so a count would
                // stick at 1 when the report arrives after the card was created.
                from: 0
                to: 1
                value: card.total > 0 ? card.finished / card.total : 0
                Accessible.name: qsTr("Report progress")
            }
            Row {
                id: count
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                spacing: card.px(8)
                Repeater {
                    model: card.total === 0 ? [qsTr("Nothing counted")]
                         : [card.finished + "/" + card.total, Math.round(100 * card.finished / card.total) + "%"]
                    Text {
                        required property string modelData
                        text: modelData
                        color: FaifoTheme.t.textSecondary
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: card.px(13)
                        font.features: { "tnum": 1 }
                    }
                }
            }
        }

        Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }

        Kit.FaifoSegmentedControl {
            visible: card.ledger
            options: [qsTr("Open"), qsTr("All")]
            currentIndex: card.showClosed ? 1 : 0
            onActivated: index => card.showClosed = index === 1
        }

        Repeater {
            model: card.groups
            Column {
                id: group
                required property var modelData
                readonly property bool open: card.groupOpen(modelData)
                readonly property var shown: modelData.items.filter(item => card.showClosed || !card.closed(item))
                // Folded only beside recent work: a group of old finished items shows them all.
                readonly property var recent: shown.filter(item => !card.earlier(item))
                readonly property var folded: recent.length > 0 ? shown.filter(item => card.earlier(item)) : []
                readonly property bool earlierOpen: card.openEarlier[modelData.title] === true
                visible: shown.length > 0
                width: parent.width
                spacing: card.px(2)

                // A group: its state, title and count; it opens and closes its items.
                Rectangle {
                    id: groupRow
                    readonly property string state: card.groupStatus(group.modelData.items)
                    readonly property int counted: card.counted(group.modelData.items).length
                    width: parent.width
                    height: card.px(36)
                    radius: card.px(5)
                    color: groupArea.containsMouse ? FaifoTheme.t.surfaceHover : "transparent"
                    border.color: groupRow.activeFocus ? FaifoTheme.t.focusBorder : "transparent"
                    activeFocusOnTab: true
                    Accessible.role: Accessible.Button
                    Accessible.name: group.modelData.title + ", " + card.statusLabel(state)
                                     + (counted > 0 ? ", " + qsTr("%1 of %2 done").arg(card.done(group.modelData.items)).arg(counted) : "")
                    Accessible.description: group.open ? qsTr("Expanded") : qsTr("Collapsed")
                    Accessible.onPressAction: card.toggleGroup(group.modelData)
                    Keys.onSpacePressed: card.toggleGroup(group.modelData)
                    Keys.onReturnPressed: card.toggleGroup(group.modelData)
                    Row {
                        x: card.px(6)
                        width: parent.width - x - groupCount.width - card.px(20)
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: card.px(10)
                        Kit.FaifoIcon { name: group.open ? "chevron-down" : "chevron-right"; box: card.px(14); color: FaifoTheme.t.textMuted; anchors.verticalCenter: parent.verticalCenter }
                        Kit.FaifoIcon {
                            name: card.statusIcon(groupRow.state)
                            box: card.px(16)
                            color: card.statusColor(groupRow.state)
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            id: groupTitle
                            width: Math.min(implicitWidth, parent.width - card.px(50))
                            anchors.verticalCenter: parent.verticalCenter
                            elide: Text.ElideRight
                            text: group.modelData.title
                            color: FaifoTheme.t.textMain
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: card.px(14)
                            font.weight: Font.Medium
                        }
                    }
                    Text {
                        id: groupCount
                        anchors.right: parent.right
                        anchors.rightMargin: card.px(8)
                        anchors.verticalCenter: parent.verticalCenter
                        text: groupRow.counted > 0 ? card.done(group.modelData.items) + "/" + groupRow.counted : qsTr("Cancelled")
                        color: FaifoTheme.t.textSecondary
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: card.px(13)
                        font.features: { "tnum": 1 }
                    }
                    Kit.FaifoToolTip { visible: groupArea.containsMouse && groupTitle.truncated; text: group.modelData.title }
                    MouseArea {
                        id: groupArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: card.toggleGroup(group.modelData)
                    }
                }

                // The group's items, each opening its evidence and next step.
                Repeater {
                    model: !group.open ? [] : group.folded.length === 0 ? group.shown
                         : group.earlierOpen ? group.recent.concat(group.folded) : group.recent
                    Column {
                        id: entry
                        required property var modelData
                        readonly property bool expanded: card.openItem === modelData.key
                        readonly property string change: card.change(modelData)
                        readonly property var next: modelData.next || null
                        readonly property bool stale: card.stale(modelData)
                        width: parent.width
                        spacing: 0

                        Rectangle {
                            id: itemRow
                            width: parent.width
                            height: card.px(32)
                            radius: card.px(5)
                            color: entry.expanded ? FaifoTheme.t.panelBgSubtle
                                : itemArea.containsMouse ? FaifoTheme.t.surfaceHover : "transparent"
                            border.color: itemRow.activeFocus ? FaifoTheme.t.focusBorder : "transparent"
                            activeFocusOnTab: true
                            Accessible.role: Accessible.Button
                            Accessible.name: entry.modelData.title + ", " + card.statusLabel(entry.modelData.status)
                                             + (!card.closed(entry.modelData) && entry.next ? ", " + card.owner(entry.next.owner) : "")
                            Accessible.description: entry.expanded ? qsTr("Expanded") : qsTr("Collapsed")
                            Accessible.onPressAction: itemArea.toggle()
                            Keys.onSpacePressed: itemArea.toggle()
                            Keys.onReturnPressed: itemArea.toggle()
                            Row {
                                x: card.px(30)
                                width: parent.width - x - ownerText.width - card.px(16)
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: card.px(8)
                                Kit.FaifoIcon {
                                    name: card.statusIcon(entry.modelData.status)
                                    box: card.px(14)
                                    color: card.statusColor(entry.modelData.status)
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                Text {
                                    id: itemTitle
                                    width: Math.min(implicitWidth, parent.width - card.px(22) - (changeBadge.visible ? changeBadge.width + card.px(8) : 0))
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: entry.modelData.title
                                    elide: Text.ElideRight
                                    color: entry.modelData.status === "cancelled" || entry.stale ? FaifoTheme.t.textMuted : FaifoTheme.t.textMain
                                    font.strikeout: entry.modelData.status === "cancelled"
                                    font.family: FaifoTheme.fontFamily
                                    font.pixelSize: card.px(13)
                                }
                                Kit.FaifoBadge {
                                    id: changeBadge
                                    objectName: "workReportItemBadge"
                                    visible: entry.change !== "" || entry.stale
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: entry.change === "new" ? qsTr("New") : entry.change !== "" ? qsTr("Updated")
                                        : qsTr("No update for %1 turns").arg(card.turn - (entry.modelData.updated_turn || 0))
                                    tone: entry.change !== "" ? FaifoTheme.BadgeTone.Info : FaifoTheme.BadgeTone.Neutral
                                }
                            }
                            Text {
                                id: ownerText
                                anchors.right: parent.right
                                anchors.rightMargin: card.px(8)
                                anchors.verticalCenter: parent.verticalCenter
                                text: card.closed(entry.modelData) || !entry.next
                                      ? card.statusLabel(entry.modelData.status) : card.owner(entry.next.owner)
                                color: !card.closed(entry.modelData) && !entry.stale && entry.next && entry.next.owner === "user"
                                       ? FaifoTheme.t.warning : FaifoTheme.t.textMuted
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: card.px(12)
                            }
                            Kit.FaifoToolTip { visible: itemArea.containsMouse && itemTitle.truncated; text: entry.modelData.title }
                            MouseArea {
                                id: itemArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                function toggle() { card.openItem = entry.expanded ? "" : entry.modelData.key }
                                onClicked: toggle()
                            }
                        }

                        // Evidence, what remains, the next step and what was verified.
                        Column {
                            visible: entry.expanded
                            x: card.px(52)
                            width: parent.width - x - card.px(8)
                            topPadding: card.px(4)
                            bottomPadding: card.px(10)
                            spacing: card.px(6)
                            Repeater {
                                model: [[qsTr("Result"), entry.modelData.evidence || ""],
                                        [qsTr("Remaining"), entry.modelData.remaining || ""],
                                        [qsTr("Next"), entry.next ? entry.next.action + " · " + card.owner(entry.next.owner) : ""]]
                                Row {
                                    required property var modelData
                                    visible: modelData[1] !== ""
                                    width: parent.width
                                    spacing: card.px(12)
                                    Text {
                                        width: card.px(72)
                                        text: parent.modelData[0]
                                        color: FaifoTheme.t.textMuted
                                        font.family: FaifoTheme.fontFamily
                                        font.pixelSize: card.px(12)
                                    }
                                    Text {
                                        width: parent.width - card.px(84)
                                        wrapMode: Text.Wrap
                                        textFormat: Text.PlainText
                                        text: parent.modelData[1]
                                        color: FaifoTheme.t.textSecondary
                                        font.family: FaifoTheme.fontFamily
                                        font.pixelSize: card.px(12)
                                    }
                                }
                            }
                            Row {
                                visible: (entry.modelData.verified || []).length > 0
                                width: parent.width
                                spacing: card.px(12)
                                Text {
                                    width: card.px(72)
                                    text: qsTr("Verified")
                                    color: FaifoTheme.t.textMuted
                                    font.family: FaifoTheme.fontFamily
                                    font.pixelSize: card.px(12)
                                }
                                Flow {
                                    width: parent.width - card.px(84)
                                    spacing: card.px(6)
                                    Repeater {
                                        model: entry.modelData.verified || []
                                        Kit.FaifoBadge { required property string modelData; text: card.check(modelData); tone: FaifoTheme.BadgeTone.Success }
                                    }
                                }
                            }
                        }
                    }
                }

                // The group's finished history, folded.
                Rectangle {
                    id: earlierRow
                    objectName: "workReportEarlier"
                    visible: group.open && group.folded.length > 0
                    width: parent.width
                    height: card.px(28)
                    radius: card.px(5)
                    color: earlierArea.containsMouse ? FaifoTheme.t.surfaceHover : "transparent"
                    border.color: earlierRow.activeFocus ? FaifoTheme.t.focusBorder : "transparent"
                    activeFocusOnTab: visible
                    Accessible.role: Accessible.Button
                    Accessible.name: earlierText.text
                    Accessible.description: group.earlierOpen ? qsTr("Expanded") : qsTr("Collapsed")
                    Accessible.onPressAction: card.toggleEarlier(group.modelData)
                    Keys.onSpacePressed: card.toggleEarlier(group.modelData)
                    Keys.onReturnPressed: card.toggleEarlier(group.modelData)
                    Row {
                        x: card.px(30)
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: card.px(8)
                        Kit.FaifoIcon { name: group.earlierOpen ? "chevron-down" : "chevron-right"; box: card.px(12); color: FaifoTheme.t.textMuted; anchors.verticalCenter: parent.verticalCenter }
                        Text {
                            id: earlierText
                            anchors.verticalCenter: parent.verticalCenter
                            text: group.earlierOpen ? qsTr("Hide earlier finished items")
                                : qsTr("Finished earlier (%1)").arg(group.folded.length)
                            color: FaifoTheme.t.textMuted
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: card.px(12)
                        }
                    }
                    MouseArea {
                        id: earlierArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: card.toggleEarlier(group.modelData)
                    }
                }
            }
        }

        Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }

        // While a turn runs: its live activity. Otherwise the next step and who takes it; in the
        // transcript it opens the Report tab.
        Rectangle {
            id: footer
            readonly property var next: card.items.find(item => (item.status === "active" || item.status === "blocked") && item.next)
                                        || card.items.find(item => item.status === "waiting" && item.next)
            readonly property bool opens: !card.ledger && !card.running
            readonly property string label: card.running ? (card.activity || qsTr("Agent is working…"))
                : next ? qsTr("Next · %1 · %2").arg(next.next.action).arg(card.owner(next.next.owner))
                : card.total > 0 && card.finished === card.total
                    ? (card.ledger || badge.failed || badge.stopped
                        ? qsTr("No outstanding recorded items") : qsTr("Nothing left to do")) : ""
            objectName: "workReportFooter"
            width: parent.width
            height: card.px(card.ledger ? 20 : 28)
            radius: card.px(5)
            color: footerArea.containsMouse ? FaifoTheme.t.surfaceHover : "transparent"
            border.color: footer.activeFocus ? FaifoTheme.t.focusBorder : "transparent"
            activeFocusOnTab: opens
            Accessible.role: opens ? Accessible.Button : Accessible.StaticText
            Accessible.name: opens ? (label.length > 0 ? label + ". " : "") + qsTr("Open the report") : label
            Accessible.onPressAction: if (opens) card.openRequested()
            Keys.onSpacePressed: if (opens) card.openRequested()
            Keys.onReturnPressed: if (opens) card.openRequested()
            Row {
                x: card.ledger ? 0 : card.px(6)
                width: parent.width - x - when.width - card.px(20)
                anchors.verticalCenter: parent.verticalCenter
                spacing: card.px(8)
                Kit.FaifoActivityIndicator {
                    objectName: "workReportActivity"
                    visible: card.running
                    running: card.animate
                    anchors.verticalCenter: parent.verticalCenter
                }
                Kit.FaifoIcon { visible: footer.opens; name: "chevron-right"; box: card.px(14); color: FaifoTheme.t.textMuted; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    width: parent.width - (footer.opens || card.running ? card.px(24) : 0)
                    anchors.verticalCenter: parent.verticalCenter
                    elide: Text.ElideRight
                    textFormat: Text.PlainText
                    text: footer.label
                    color: FaifoTheme.t.textSecondary
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: card.px(13)
                }
            }
            Text {
                id: when
                anchors.right: parent.right
                anchors.rightMargin: card.ledger ? 0 : card.px(8)
                anchors.verticalCenter: parent.verticalCenter
                text: card.running ? qsTr("Now") : card.ledger ? qsTr("Updated in turn %1").arg(card.turn) : qsTr("Open report")
                color: FaifoTheme.t.textMuted
                font.family: FaifoTheme.fontFamily
                font.pixelSize: card.px(12)
            }
            MouseArea {
                id: footerArea
                visible: footer.opens
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: card.openRequested()
            }
        }
    }
}
