import Faifo
import QtQuick
import Faifo as Kit
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Effects
import QtQuick.Layouts

Rectangle {
    id: sidebarRoot
    required property var workspace
    objectName: "conversationSidebar"
    SplitView.preferredWidth: 216
    SplitView.minimumWidth: 188
    SplitView.maximumWidth: Math.max(188, workspace.width - 326)
    color: FaifoTheme.t.sidebarBg

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        AgentProductNavigation {
            workspace: sidebarRoot.workspace
            compactHeight: sidebarRoot.height < 790
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
        }

        Kit.FaifoGroupHeader {
            id: repositoryGroup
            objectName: "sidebarRepositoryGroup"
            Layout.fillWidth: true
            Layout.leftMargin: FaifoTheme.px(6, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(6, FaifoTheme.zoom)
            name: agentHost.repositoryName || "Open repository"
            onActionTriggered: agentHost.requestNewSession()
        }

        ListView {
            id: conversationList
            objectName: "sidebarConversationList"
            visible: repositoryGroup.expanded
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: FaifoTheme.px(8, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(8, FaifoTheme.zoom)
            spacing: FaifoTheme.px(2, FaifoTheme.zoom)
            clip: true
            // A keyed model: an update edits or moves rows in place, so switching conversations
            // neither rebuilds the rows nor scrolls the list back to the top.
            model: agentHost.conversationList
            // A new conversation, or one that starts running, comes first and is scrolled to.
            readonly property string firstConversationId: (agentHost.conversations || []).length > 0 ? agentHost.conversations[0].id : ""
            onFirstConversationIdChanged: Qt.callLater(function () {
                conversationList.positionViewAtBeginning();
            })

            delegate: Kit.FaifoConversationRow {
                id: conversationRow
                required property var modelData
                readonly property string conversationId: modelData.id
                property alias contextMenu: conversationMenu
                property alias renameMenuItem: renameConversationMenuItem
                objectName: "conversationRow_" + conversationId
                width: conversationList.width
                text: modelData.title || "New conversation"
                number: modelData.number || ""
                checked: !!modelData.active
                // A resting turn whose job is live waits on it; the desktop sidebar's rows read the same facts.
                readonly property bool waitsOnJob: !modelData.running && (modelData.liveJobs || 0) > 0
                status: modelData.needsInput ? Kit.FaifoTheme.ConversationStatus.NeedsInput : modelData.awaitingReply ? Kit.FaifoTheme.ConversationStatus.AwaitingReply : modelData.running ? Kit.FaifoTheme.ConversationStatus.Working : /fail|error|disconnect|missing/i.test(modelData.status || "") ? Kit.FaifoTheme.ConversationStatus.Error : waitsOnJob ? Kit.FaifoTheme.ConversationStatus.WaitingOnTask : /stop/i.test(modelData.status || "") ? Kit.FaifoTheme.ConversationStatus.Stopped : modelData.started ? Kit.FaifoTheme.ConversationStatus.Completed : Kit.FaifoTheme.ConversationStatus.NotStarted
                // Opening a conversation loads its transcript ("Saved conversation", "Loading
                // conversation…", "Ready"); that is not the conversation's state, so its row
                // keeps the state label rather than flickering through those steps.
                readonly property bool restingStatus: ["Saved conversation", "Loading conversation…", "Ready"].indexOf(modelData.status || "") >= 0
                statusLabel: waitsOnJob && status !== Kit.FaifoTheme.ConversationStatus.Error ? Kit.FaifoTheme.conversationStatusLabel(status) + " · " + (modelData.jobTitle || "Background job") : (!restingStatus && modelData.status) || Kit.FaifoTheme.conversationStatusLabel(status)
                // The Working indicator's policy (docs/design-system.md): spin unless reduced motion,
                // restoring, hidden, minimized or scrolled away. Behind another app the kit clock
                // slows to 4 steps a second rather than stopping.
                readonly property bool animationAllowed: agentHost.workingMotionEnabled && !agentHost.restoringHistory && workspace.visible && workspace.Window.visibility !== Window.Minimized && workspace.Window.visibility !== Window.Hidden && visible && y + height >= conversationList.contentY && y <= conversationList.contentY + conversationList.height
                // Preserve the host's motion/visibility policy while sharing the kit clock.
                function syncClock() {
                    const active = spins && animationAllowed;
                    if (holdsClock !== active) {
                        holdsClock = active;
                        Kit.FaifoTheme.holdAnimationClock(active);
                    }
                }
                onAnimationAllowedChanged: syncClock()
                MouseArea {
                    id: conversationMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: Qt.PointingHandCursor
                    onClicked: mouse => {
                        if (mouse.button === Qt.RightButton) {
                            conversationMenu.popup();
                        } else {
                            agentHost.selectConversation(conversationId);
                            workspace.focusPrompt();
                        }
                    }
                    onDoubleClicked: mouse => {
                        if (mouse.button === Qt.LeftButton) {
                            mouse.accepted = true;
                            Qt.callLater(function () {
                                agentHost.requestRenameConversation(conversationId);
                            });
                        }
                    }
                }
                Kit.FaifoMenu {
                    id: conversationMenu
                    objectName: "conversationContextMenu"
                    Kit.FaifoMenuItem {
                        id: renameConversationMenuItem
                        objectName: "renameConversationMenuItem"
                        text: "Rename…"
                        iconName: "edit"
                        onTriggered: Qt.callLater(() => agentHost.requestRenameConversation(conversationId))
                    }
                    Kit.FaifoMenuItem {
                        objectName: "forkConversationMenuItem"
                        text: "Fork conversation"
                        iconName: "branch"
                        enabled: modelData.forkable === true
                        onTriggered: Qt.callLater(() => agentHost.requestForkConversation(conversationId))
                    }
                    Kit.FaifoMenuItem {
                        objectName: "changeConversationWorktreeMenuItem"
                        text: "Change worktree…"
                        iconName: "branch"
                        onTriggered: Qt.callLater(() => agentHost.requestConversationWorktree(conversationId))
                    }
                    // The reference other conversations use to message this one.
                    Kit.FaifoMenuItem {
                        objectName: "copyConversationReferenceMenuItem"
                        readonly property string reference: modelData.number ? "@agent/" + modelData.number : ""
                        // Hidden and disabled together: menu keys skip disabled items only.
                        visible: reference.length > 0
                        enabled: visible
                        height: visible ? implicitHeight : 0
                        text: "Copy reference"
                        iconName: "copy"
                        shortcut: reference
                        onTriggered: agentHost.copyText(reference)
                    }
                    Kit.FaifoMenuSeparator {}
                    Kit.FaifoMenuItem {
                        objectName: "archiveConversationMenuItem"
                        text: "Archive"
                        iconName: "archive"
                        onTriggered: Qt.callLater(() => agentHost.requestArchiveConversation(conversationId))
                    }
                    Kit.FaifoMenuItem {
                        objectName: "deleteConversationMenuItem"
                        text: "Delete…"
                        iconName: "trash"
                        danger: true
                        enabled: !modelData.running
                        onTriggered: Qt.callLater(() => agentHost.requestDeleteConversation(conversationId))
                    }
                }
            }
        }

        Item {
            id: weeklyFooter
            objectName: "weeklyLimitFooter"
            property var quota: agentHost.statusProvider === "codex" ? agentHost.weeklyLimit : ({})
            visible: agentHost.statusProvider.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: FaifoTheme.px(58, FaifoTheme.zoom)
            RowLayout {
                anchors.left: parent.left
                anchors.leftMargin: FaifoTheme.px(12, FaifoTheme.zoom)
                anchors.right: parent.right
                anchors.rightMargin: FaifoTheme.px(8, FaifoTheme.zoom)
                anchors.top: parent.top
                anchors.topMargin: FaifoTheme.px(8, FaifoTheme.zoom)
                spacing: FaifoTheme.px(4, FaifoTheme.zoom)
                Text {
                    text: "Usage"
                    color: FaifoTheme.t.textSecondary
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                }
                Item {
                    Layout.fillWidth: true
                }
                Text {
                    objectName: "weeklyLimitValue"
                    text: weeklyFooter.quota.available ? Math.round(weeklyFooter.quota.usedPercent) + "% used" : weeklyFooter.quota.loading ? "Loading..." : "--"
                    color: FaifoTheme.t.textMuted
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                }
                Basic.ToolButton {
                    id: refreshWeeklyLimitButton
                    objectName: "refreshWeeklyLimitButton"
                    Layout.preferredWidth: FaifoTheme.px(22, FaifoTheme.zoom)
                    Layout.preferredHeight: FaifoTheme.px(24, FaifoTheme.zoom)
                    enabled: agentHost.statusProvider === "codex" && agentHost.agentAvailable && !weeklyFooter.quota.loading
                    contentItem: Item {
                        implicitWidth: FaifoTheme.px(16, FaifoTheme.zoom)
                        implicitHeight: implicitWidth
                        FaifoIcon {
                            anchors.centerIn: parent
                            box: Math.min(parent.width, parent.height)
                            name: FaifoTheme.iconForLucide("rotate-ccw")
                            color: FaifoTheme.t.textMuted
                        }
                    }
                    background: Rectangle {
                        color: parent.hovered ? FaifoTheme.t.surfaceHover : "transparent"
                        radius: FaifoTheme.px(4, FaifoTheme.zoom)
                    }
                    onClicked: agentHost.requestWeeklyLimit()
                    FaifoToolTip {
                        objectName: "ketToolTip"
                        visible: refreshWeeklyLimitButton.hovered
                        text: "Refresh weekly limit"
                    }
                    Accessible.name: "Refresh weekly limit"
                }
            }
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.margins: FaifoTheme.px(12, FaifoTheme.zoom)
                anchors.bottom: parent.bottom
                anchors.bottomMargin: FaifoTheme.px(12, FaifoTheme.zoom)
                height: FaifoTheme.px(3, FaifoTheme.zoom)
                color: FaifoTheme.t.panelBorder
                Rectangle {
                    objectName: "weeklyLimitProgress"
                    height: parent.height
                    width: parent.width * (weeklyFooter.quota.available ? Math.min(1, Math.max(0, weeklyFooter.quota.usedPercent / FaifoTheme.px(100, FaifoTheme.zoom))) : 0)
                    color: weeklyFooter.quota.usedPercent >= 90 ? FaifoTheme.t.warning : FaifoTheme.t.accent
                }
                MouseArea {
                    id: weeklyLimitMouse
                    anchors.fill: parent
                    anchors.margins: -FaifoTheme.px(5, FaifoTheme.zoom)
                    hoverEnabled: true
                    FaifoToolTip {
                        objectName: "ketToolTip"
                        visible: weeklyLimitMouse.containsMouse
                        text: weeklyFooter.quota.available ? (weeklyFooter.quota.resetsAt > 0 ? "Resets " + Qt.formatDateTime(new Date(weeklyFooter.quota.resetsAt * 1000), "ddd, dd MMM yyyy hh:mm") : "Reset time unavailable") : "Weekly limit unavailable"
                    }
                }
            }
            Rectangle {
                anchors.top: parent.top
                width: parent.width
                height: 1
                color: FaifoTheme.t.panelBorder
            }
        }

        Basic.Button {
            id: settingsNavigationButton
            objectName: "productNavigation_settings"
            Layout.fillWidth: true
            Layout.preferredHeight: FaifoTheme.px(34, FaifoTheme.zoom)
            Layout.leftMargin: FaifoTheme.px(8, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(8, FaifoTheme.zoom)
            Layout.topMargin: FaifoTheme.px(4, FaifoTheme.zoom)
            padding: 0
            onClicked: agentHost.requestSettings()
            contentItem: RowLayout {
                anchors.fill: parent
                anchors.leftMargin: FaifoTheme.px(9, FaifoTheme.zoom)
                anchors.rightMargin: FaifoTheme.px(9, FaifoTheme.zoom)
                spacing: FaifoTheme.px(9, FaifoTheme.zoom)
                FaifoIcon {
                    Layout.preferredWidth: FaifoTheme.px(16, FaifoTheme.zoom)
                    Layout.preferredHeight: FaifoTheme.px(16, FaifoTheme.zoom)
                    name: FaifoTheme.iconForLucide("settings")
                    color: FaifoTheme.t.textMuted
                    box: FaifoTheme.px(16, FaifoTheme.zoom)
                }
                Text {
                    Layout.fillWidth: true
                    text: "Settings"
                    color: FaifoTheme.t.textSecondary
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                }
                Text {
                    text: Qt.platform.os === "osx" ? "⌘ ," : "Ctrl ,"
                    color: FaifoTheme.t.textMuted
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.dayDividerRecipe(FaifoTheme.dark, FaifoTheme.zoom).fontPixels
                }
            }
            background: Rectangle {
                radius: FaifoTheme.px(6, FaifoTheme.zoom)
                color: settingsNavigationButton.hovered ? FaifoTheme.t.surfaceHover : "transparent"
                border.color: settingsNavigationButton.visualFocus ? FaifoTheme.t.colorFocus : "transparent"
            }
            Accessible.name: "Settings"
        }

        Item {
            objectName: "productIdentity"
            Layout.fillWidth: true
            Layout.preferredHeight: FaifoTheme.px(54, FaifoTheme.zoom)
            Layout.leftMargin: FaifoTheme.px(8, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(8, FaifoTheme.zoom)

            Rectangle {
                anchors.fill: parent
                anchors.margins: FaifoTheme.px(2, FaifoTheme.zoom)
                radius: FaifoTheme.px(6, FaifoTheme.zoom)
                color: identityMouse.containsMouse ? FaifoTheme.t.surfaceHover : "transparent"
            }
            Rectangle {
                anchors.left: parent.left
                anchors.leftMargin: FaifoTheme.px(9, FaifoTheme.zoom)
                anchors.verticalCenter: parent.verticalCenter
                width: FaifoTheme.px(25, FaifoTheme.zoom)
                height: FaifoTheme.px(25, FaifoTheme.zoom)
                radius: FaifoTheme.px(13, FaifoTheme.zoom)
                color: FaifoTheme.t.accentMuted
                Text {
                    anchors.centerIn: parent
                    text: "KP"
                    color: FaifoTheme.t.tabActiveText
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.dayDividerRecipe(FaifoTheme.dark, FaifoTheme.zoom).fontPixels
                    font.weight: Font.Bold
                }
            }
            Column {
                anchors.left: parent.left
                anchors.leftMargin: FaifoTheme.px(43, FaifoTheme.zoom)
                anchors.right: identityChevron.left
                anchors.rightMargin: FaifoTheme.px(7, FaifoTheme.zoom)
                anchors.verticalCenter: parent.verticalCenter
                spacing: 1
                Text {
                    width: parent.width
                    text: "FaifoCode"
                    color: FaifoTheme.t.textMain
                    elide: Text.ElideRight
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                    font.weight: Font.DemiBold
                }
                Text {
                    width: parent.width
                    text: "Personal workspace"
                    color: FaifoTheme.t.textMuted
                    elide: Text.ElideRight
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.dayDividerRecipe(FaifoTheme.dark, FaifoTheme.zoom).fontPixels
                }
            }
            FaifoIcon {
                id: identityChevron
                anchors.right: parent.right
                anchors.rightMargin: FaifoTheme.px(10, FaifoTheme.zoom)
                anchors.verticalCenter: parent.verticalCenter
                width: FaifoTheme.px(14, FaifoTheme.zoom)
                height: FaifoTheme.px(14, FaifoTheme.zoom)
                name: FaifoTheme.iconForLucide("chevron-down")
                color: FaifoTheme.t.textMuted
                box: FaifoTheme.px(14, FaifoTheme.zoom)
            }
            MouseArea {
                id: identityMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: agentHost.requestProductNavigation("connections")
                Accessible.name: "Account and connections"
            }
        }
    }
}
