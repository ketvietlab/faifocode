import Faifo
import QtQuick
import Faifo as Kit
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts

Popup {
    id: root
    objectName: "usageLimitsPopover"
    readonly property var look: Kit.FaifoTheme.menuRecipe(Kit.FaifoTheme.dark, Kit.FaifoTheme.zoom)
    readonly property var contextLook: Kit.FaifoTheme.meterRecipe(Kit.FaifoTheme.dark, Kit.FaifoTheme.zoom, false, barPercent / 100)
    property var workspace
    // Context is supplied only when a provider reports an exact active-window value.
    property var contextUsage: ({})
    // Account-scoped rows: [{ id, label, usedPercent, resetsAt, available }].
    property var limitRows: []
    property bool claude: false
    // The limit FaifoCode holds this team member to, as {role, tokens, reviewing}; null without one.
    property var teamLimit: null
    // The workspace measures the context, so the card and the composer's ring cannot differ.
    property real scaleTokens: 0
    property real contextPercent: 0
    property bool turnRunning: false
    readonly property real barPercent: clamp(contextPercent)
    readonly property real windowTokens: contextAvailable ? Number(contextUsage.limitTokens) : 0
    readonly property string compactionText: {
        const percent = Math.round(Number(contextUsage.autoCompactPercent) || 0)
        const native = percent > 0 ? "Compacts automatically at " + percent + "%"
                                   : "Context compaction is managed by the provider"
        if (!teamLimit)
            return native
        const limit = tokenLimit(teamLimit.tokens)
        const used = contextAvailable ? Number(contextUsage.usedTokens) : 0
        if (teamLimit.role === "developer" && used >= teamLimit.tokens)
            return native + ". " + limit + " reached: the team's next message starts a new context"
        if (teamLimit.role === "developer")
            return native + ". From " + limit + ", the team's next message starts a new context"
        // Idle above the limit (lowered since the turn ended), nothing is about to compact.
        if (turnRunning && used > teamLimit.tokens) {
            // The engine leaves a reviewer alone without an unfinished review task.
            const over = teamLimit.role === "reviewer" && !teamLimit.reviewing
                       ? "Over " + limit + ": no unfinished review task, so this turn ends without compacting"
                       : "Over " + limit + ": compacts when this turn ends"
            return percent > 0 ? native + ". " + over : over
        }
        // A reviewer compacts only while the task it reviews is unfinished.
        const turn = teamLimit.role === "reviewer" ? "a review turn" : "a turn"
        return percent > 0 ? native + " and after " + turn + " above " + limit
                           : "Compacts after " + turn + " that ends above " + limit
    }
    // Whole thousands are short; any other limit is shown in full, since it is exact.
    function tokenLimit(tokens) {
        if (tokens % 1000 !== 0)
            return Number(tokens).toLocaleString(Qt.locale("en_US"), "f", 0) + " tokens"
        return (tokens >= 1000000 ? tokens / 1000000 + "M" : tokens / 1000 + "K") + " tokens"
    }
    property var sessionUsage: ({})
    property var accountUsage: ({})
    signal accountRefreshRequested()
    // Without an API key the cost figures are an estimate the user does not pay per token, so
    // the conversation and organization blocks wait behind one row, closed each time it opens.
    readonly property bool costFolds: claude && sessionUsage.mode !== "api_key"
    property bool costExpanded: false
    readonly property bool costShown: claude && (!costFolds || costExpanded)
    // Whether opening the popover reads organization usage now; folded, expanding reads it.
    readonly property bool readsAccountOnOpen: claude && !costFolds
    function toggleCostDetails() {
        costExpanded = !costExpanded
        if (costExpanded && visible) accountRefreshRequested()
    }
    // A first report that names an API key while the popover is open shows both blocks at
    // once, so it reads organization usage as opening would have.
    onCostFoldsChanged: if (claude && !costFolds && visible) accountRefreshRequested()
    property bool compactEnabled: false
    signal compactRequested()
    // CloseOnPressOutside runs before the anchor click; skip the matching reopen.
    property bool suppressAnchorOpen: false

    readonly property bool contextAvailable: contextUsage && contextUsage.available === true
                                         && Number(contextUsage.limitTokens) > 0
    readonly property color panelColor: look.background
    readonly property color trackColor: contextLook.track
    readonly property color primaryColor: FaifoTheme.t.accent
    readonly property color mutedColor: FaifoTheme.t.textMuted
    readonly property color mainColor: FaifoTheme.t.textMain

    width: FaifoTheme.px(430, FaifoTheme.zoom)
    padding: 0
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onAboutToShow: costExpanded = false
    onAboutToHide: {
        suppressAnchorOpen = true
        Qt.callLater(function() { suppressAnchorOpen = false })
    }

    function toggleFromAnchor() {
        if (visible) {
            close()
            return
        }
        if (suppressAnchorOpen) {
            suppressAnchorOpen = false
            return
        }
        open()
    }

    function clamp(value) {
        return Math.max(0, Math.min(100, Number(value) || 0))
    }
    function compactNumber(value) {
        const number = Number(value)
        if (!isFinite(number)) return "--"
        if (number >= 1000000) return (number / 1000000).toFixed(number % 1000000 ? 1 : 0) + "m"
        if (number >= 1000) return Math.round(number / 1000) + "k"
        return Math.round(number).toString()
    }
    function resetText(value) {
        if (!value) return "Reset time unavailable"
        const millis = Number(value) > 100000000000 ? Number(value) : Number(value) * 1000
        const date = new Date(millis)
        return isNaN(date.getTime()) ? "Reset time unavailable"
                                   : "Resets " + Qt.formatDateTime(date, "ddd, dd MMM  h:mm AP")
    }
    function progressColor(percent) {
        return Kit.FaifoTheme.meterRecipe(Kit.FaifoTheme.dark, Kit.FaifoTheme.zoom, false, clamp(percent) / 100).fill
    }

    background: Rectangle {
        color: root.panelColor
        radius: root.look.radius
        border.width: 1
        border.color: root.look.border
    }

    contentItem: Flickable {
        clip: true
        implicitHeight: Math.min(body.implicitHeight, root.parent ? root.parent.height - 16 : 640)
        contentHeight: body.implicitHeight
        contentWidth: width
        boundsBehavior: Flickable.StopAtBounds
        Basic.ScrollBar.vertical: Basic.ScrollBar { }
        ColumnLayout {
            id: body
            width: parent.width
            spacing: 0
            Item {
                Layout.fillWidth: true
                Layout.leftMargin: FaifoTheme.px(16, FaifoTheme.zoom)
                Layout.rightMargin: FaifoTheme.px(16, FaifoTheme.zoom)
                Layout.topMargin: FaifoTheme.px(15, FaifoTheme.zoom)
                Layout.bottomMargin: root.contextAvailable ? 14 : 15
                implicitHeight: contextColumn.implicitHeight

                ColumnLayout {
                    id: contextColumn
                    anchors.fill: parent
                    spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                        Text {
                            text: "Context window"
                            color: root.mainColor
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: FaifoTheme.markdownRecipe(FaifoTheme.dark, FaifoTheme.zoom).bodyPixels
                        }
                        Item { Layout.fillWidth: true }
                        Text {
                            objectName: "contextUsageValue"
                            text: root.contextAvailable
                                  ? root.compactNumber(root.contextUsage.usedTokens) + " / "
                                    + root.compactNumber(root.scaleTokens) + " ("
                                    + Math.round(root.contextPercent) + "%)"
                                  : "Not reported"
                            color: root.contextAvailable ? root.mutedColor : FaifoTheme.t.textDisabled
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: FaifoTheme.markdownRecipe(FaifoTheme.dark, FaifoTheme.zoom).bodyPixels
                        }
                    }

                    Rectangle {
                        visible: root.contextAvailable
                        Layout.fillWidth: true
                        Layout.preferredHeight: root.contextLook.trackHeight
                        radius: height / 2
                        color: root.trackColor
                        Rectangle {
                            objectName: "contextUsageProgress"
                            width: parent.width * root.barPercent / 100
                            height: parent.height
                            radius: height / 2
                            color: root.progressColor(root.barPercent)
                        }
                        Rectangle {
                            objectName: "contextAutoCompactMark"
                            // The provider states it against its own window; past a smaller
                            // team limit it has no place on the bar.
                            readonly property real percent: root.scaleTokens > 0
                                ? (Number(root.contextUsage.autoCompactPercent) || 0) * root.windowTokens / root.scaleTokens : 0
                            visible: percent > 0 && percent <= 100
                            x: Math.max(0, Math.min(parent.width - width, parent.width * percent / 100))
                            width: FaifoTheme.px(2, FaifoTheme.zoom)
                            height: parent.height + FaifoTheme.px(4, FaifoTheme.zoom)
                            anchors.verticalCenter: parent.verticalCenter
                            color: root.panelColor
                        }
                    }

                    Text {
                        objectName: "contextModelWindow"
                        visible: root.contextAvailable && root.scaleTokens < root.windowTokens
                        Layout.fillWidth: true
                        text: "Model window: " + root.tokenLimit(root.windowTokens)
                        wrapMode: Text.WordWrap
                        color: root.mutedColor
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                    }

                    RowLayout {
                        visible: root.contextAvailable
                        Layout.fillWidth: true
                        spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                        Text {
                            Layout.fillWidth: true
                            objectName: "contextCompactionText"
                            text: root.compactionText
                            wrapMode: Text.WordWrap
                            color: root.mutedColor
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                        }
                        Basic.Button {
                            id: compactSessionButton
                            objectName: "compactSessionButton"
                            visible: root.compactEnabled
                            enabled: root.compactEnabled
                            implicitWidth: compactText.implicitWidth + FaifoTheme.px(12, FaifoTheme.zoom)
                            implicitHeight: FaifoTheme.px(24, FaifoTheme.zoom)
                            padding: 0
                            onClicked: root.compactRequested()
                            contentItem: Text {
                                id: compactText
                                text: "Compact session"
                                color: FaifoTheme.t.accentText
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            background: Rectangle {
                                color: compactSessionButton.hovered ? FaifoTheme.t.accentSubtle : "transparent"
                                radius: FaifoTheme.px(4, FaifoTheme.zoom)
                            }
                            FaifoToolTip {
                                objectName: "ketToolTip"
                                visible: compactSessionButton.hovered
                                text: "Compact this Codex conversation"
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: FaifoTheme.px(16, FaifoTheme.zoom)
                Layout.rightMargin: FaifoTheme.px(16, FaifoTheme.zoom)
                Layout.preferredHeight: 1
                color: root.trackColor
            }

            Rectangle {
                id: costRow
                objectName: "claudeCostDetails"
                visible: root.costFolds
                Layout.fillWidth: true
                Layout.leftMargin: FaifoTheme.px(10, FaifoTheme.zoom)
                Layout.rightMargin: FaifoTheme.px(10, FaifoTheme.zoom)
                Layout.topMargin: FaifoTheme.px(6, FaifoTheme.zoom)
                Layout.bottomMargin: root.costExpanded ? 0 : FaifoTheme.px(6, FaifoTheme.zoom)
                Layout.preferredHeight: FaifoTheme.px(36, FaifoTheme.zoom)
                radius: FaifoTheme.px(5, FaifoTheme.zoom)
                color: costArea.containsMouse ? FaifoTheme.t.surfaceHover : "transparent"
                border.color: costRow.activeFocus ? FaifoTheme.t.focusBorder : "transparent"
                activeFocusOnTab: visible
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Cost details")
                Accessible.description: root.costExpanded ? qsTr("Expanded") : qsTr("Collapsed")
                Accessible.onPressAction: root.toggleCostDetails()
                Keys.onSpacePressed: root.toggleCostDetails()
                Keys.onReturnPressed: root.toggleCostDetails()
                Keys.onEnterPressed: root.toggleCostDetails()
                Row {
                    x: FaifoTheme.px(6, FaifoTheme.zoom)
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: FaifoTheme.px(10, FaifoTheme.zoom)
                    Kit.FaifoIcon {
                        name: root.costExpanded ? "chevron-down" : "chevron-right"
                        box: FaifoTheme.px(14, FaifoTheme.zoom)
                        color: root.mutedColor
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Cost details")
                        color: root.mainColor
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                    }
                }
                MouseArea {
                    id: costArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        costRow.forceActiveFocus()
                        root.toggleCostDetails()
                    }
                }
            }

            ClaudeUsageSection {
                visible: root.costShown
                workspace: root.workspace
                session: root.sessionUsage
                account: root.accountUsage
                Layout.fillWidth: true
                Layout.margins: FaifoTheme.px(16, FaifoTheme.zoom)
                onRefreshRequested: root.accountRefreshRequested()
            }
            ColumnLayout {
                visible: !root.claude || root.sessionUsage.mode !== "api_key"
                Layout.fillWidth: true
                Layout.leftMargin: FaifoTheme.px(16, FaifoTheme.zoom)
                Layout.rightMargin: FaifoTheme.px(16, FaifoTheme.zoom)
                Layout.topMargin: FaifoTheme.px(13, FaifoTheme.zoom)
                Layout.bottomMargin: FaifoTheme.px(12, FaifoTheme.zoom)
                spacing: FaifoTheme.px(11, FaifoTheme.zoom)
                Text {
                    text: "Plan usage limits"
                    color: root.mutedColor
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                }

                Repeater {
                    model: root.limitRows
                    delegate: ColumnLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: FaifoTheme.px(6, FaifoTheme.zoom)
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                            Text {
                                Layout.fillWidth: true
                                text: modelData.label || "Usage limit"
                                color: root.mainColor
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: FaifoTheme.markdownRecipe(FaifoTheme.dark, FaifoTheme.zoom).bodyPixels
                                elide: Text.ElideRight
                            }
                            Text {
                                text: modelData.available
                                      ? root.resetText(modelData.resetsAt) + "  "
                                        + Math.round(root.clamp(modelData.usedPercent)) + "%"
                                      : "Not reported"
                                color: modelData.available ? root.mutedColor : FaifoTheme.t.textDisabled
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                                horizontalAlignment: Text.AlignRight
                            }
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: root.contextLook.trackHeight
                            radius: height / 2
                            color: root.trackColor
                            Rectangle {
                                objectName: "usageLimitProgress_" + (modelData.id || index)
                                width: parent.width * (modelData.available
                                                      ? root.clamp(modelData.usedPercent) / 100 : 0)
                                height: parent.height
                                radius: height / 2
                                color: root.progressColor(root.clamp(modelData.usedPercent))
                            }
                        }
                    }
                }

                Text {
                    visible: root.limitRows.length === 0
                    text: "No plan limits are available for this provider."
                    color: FaifoTheme.t.textDisabled
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: FaifoTheme.px(16, FaifoTheme.zoom)
                Layout.rightMargin: FaifoTheme.px(16, FaifoTheme.zoom)
                Layout.preferredHeight: 1
                color: root.trackColor
            }
            Text {
                Layout.fillWidth: true
                Layout.leftMargin: FaifoTheme.px(16, FaifoTheme.zoom)
                Layout.rightMargin: FaifoTheme.px(16, FaifoTheme.zoom)
                Layout.topMargin: FaifoTheme.px(11, FaifoTheme.zoom)
                Layout.bottomMargin: FaifoTheme.px(13, FaifoTheme.zoom)
                visible: !root.claude || root.sessionUsage.mode !== "api_key"
                text: "Limits are shared across conversations for this provider."
                color: root.mutedColor
                font.family: FaifoTheme.fontFamily
                font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
                wrapMode: Text.WordWrap
            }
        }
    }
}
