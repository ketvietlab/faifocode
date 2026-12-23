import Faifo
import QtQuick
import Faifo as Kit
import QtQuick.Layouts
import QtQuick.Templates as T

Item {
    id: header
    required property var workspace
    objectName: "agentWorkspaceHeader"
    implicitHeight: FaifoTheme.px(44, FaifoTheme.zoom)

    // The desktop shell's stand-in for the title bar (AgentWorkspaceView.titleBand): with the
    // sidebar hidden, the window buttons and the sidebar toggle sit over the header's left, as
    // in the mock, and the header's content starts after them.
    readonly property var titleBand: agentHost.titleBand || ({})
    readonly property bool leading: !!titleBand.leading
    readonly property real buttonsRight: titleBand.buttonsRight || 0
    // The menu layout: the menu button (☰) leads the header when the sidebar is hidden, and the
    // window buttons take `buttonsRight` pixels at its left and `trailing` at its right.
    readonly property real trailing: titleBand.trailing || 0
    readonly property bool menuLayout: !!titleBand.menu
    // Layouts test this, never scopeChip.visible: that reads false while the title row is
    // hidden, which would feed the row's own visibility back into itself.
    readonly property bool hasScopeChip: !agentHost.compactWindow
    readonly property real inset: !leading ? 0 : sidebarToggle.visible ? sidebarToggle.x + sidebarToggle.width : menuButton.visible ? menuButton.x + menuButton.width : buttonsRight
    readonly property real contentStart: inset > 0 ? inset + FaifoTheme.px(14, FaifoTheme.zoom) : FaifoTheme.px(16, FaifoTheme.zoom)
    // Set in the header bar (AgentWorkspaceHeaderBar.qml), whose window is only as tall as the
    // header: its menus and tooltips then open as windows of their own.
    property bool windowPopups: false
    readonly property var conversationViews: ["git", "editor", "chat"]
    readonly property int conversationViewIndex: Math.max(0, conversationViews.indexOf(agentHost.conversationView))
    // The view switch leads the header at a fixed place, so switching views never moves it; the
    // rest of the row starts after it.
    readonly property real switchRoom: viewSwitch.visible ? viewSwitch.implicitWidth + FaifoTheme.px(12, FaifoTheme.zoom) : 0

    component HeaderTip: FaifoToolTip {
        property bool windowed: false
        popupType: windowed ? T.Popup.Window : T.Popup.Item
    }
    component HeaderIconButton: Kit.FaifoIconButton {
        id: iconButton
        property bool windowPopups: false
        showToolTip: !windowPopups
        HeaderTip {
            windowed: true
            visible: iconButton.windowPopups && iconButton.hovered && iconButton.text !== ""
            text: iconButton.text
        }
    }

    // Without a title bar, dragging the header's empty space moves the window and a
    // double-click does what a title bar's does. The controls above keep their own clicks.
    Item {
        objectName: "headerDragArea"
        anchors.fill: parent
        enabled: !!header.titleBand.movable
        DragHandler {
            target: null
            onActiveChanged: if (active) agentHost.requestTitleBand("move")
        }
        TapHandler {
            onDoubleTapped: agentHost.requestTitleBand("double-click")
        }
    }

    HeaderIconButton {
        id: menuButton
        objectName: "headerMenuButton"
        windowPopups: header.windowPopups
        visible: header.leading && !!header.titleBand.menu
        x: header.buttonsRight > 0 ? header.buttonsRight + FaifoTheme.px(10, FaifoTheme.zoom) : FaifoTheme.px(8, FaifoTheme.zoom)
        anchors.verticalCenter: parent.verticalCenter
        focusPolicy: Qt.TabFocus
        text: "Menu"
        onClicked: agentHost.requestTitleBand("menu")

        // Three lines (☰): the kit has no menu glyph yet.
        Column {
            anchors.centerIn: parent
            spacing: FaifoTheme.px(3, FaifoTheme.zoom)
            Repeater {
                model: 3
                Rectangle {
                    width: FaifoTheme.px(12, FaifoTheme.zoom)
                    height: Math.max(1, FaifoTheme.px(1.2, FaifoTheme.zoom))
                    color: FaifoTheme.t.textMain
                }
            }
        }
    }

    // In the same place as the sidebar's own toggle (TitleBand::toggleLeft), so it stays put
    // when the sidebar hides.
    HeaderIconButton {
        id: sidebarToggle
        objectName: "headerSidebarToggle"
        windowPopups: header.windowPopups
        visible: header.leading && !!header.titleBand.toggle
        x: menuButton.visible ? menuButton.x + menuButton.width + FaifoTheme.px(2, FaifoTheme.zoom) : header.buttonsRight > 0 ? header.buttonsRight + FaifoTheme.px(10, FaifoTheme.zoom) : FaifoTheme.px(8, FaifoTheme.zoom)
        anchors.verticalCenter: parent.verticalCenter
        iconName: "panel-left"
        // The button's text is also its tooltip, which names the keys where the host gives them.
        text: (header.titleBand.sidebarOpen === false ? "Show sidebar" : "Hide sidebar") + (header.titleBand.sidebarKeys ? " (" + header.titleBand.sidebarKeys + ")" : "")
        onClicked: agentHost.requestTitleBand("toggle-sidebar")
    }

    readonly property var selectedConversation: {
        for (const conversation of agentHost.conversations || [])
            if (conversation.active)
                return conversation;
        return ({});
    }
    // ADR 0114 (#467): a member's role, set by its team. The sidebar shows it; here it can lock
    // the worktree scope.
    readonly property var teamRole: (agentHost.teamRoles || {})[selectedConversation.sessionId || ""] || null
    readonly property var selectedWorktree: {
        for (let candidate of agentHost.worktrees) {
            if (candidate.selected)
                return candidate;
        }
        return ({});
    }
    readonly property real maximumTitleWidth: Math.max(FaifoTheme.px(160, FaifoTheme.zoom), Math.min(FaifoTheme.px(420, FaifoTheme.zoom), width * 0.45))
    readonly property string integrationBranch: teamRole ? (teamRole.integration_branch || "") : ""
    readonly property bool scopeLocked: integrationBranch.length > 0
    // The leader's own copy of the integration branch; empty from an older daemon.
    readonly property string leaderBranch: teamRole ? (teamRole.leader_branch || "") : ""
    readonly property string scopeBranch: agentHost.executionBranch || selectedWorktree.branch || "workspace"
    // The header gives way from the right as it narrows: the title elides first, then the
    // worktree keeps only its icon, then Compact window and New conversation leave (the sidebar
    // and the menus have both). The sidebar shows the conversation's @agent number. Each step is
    // measured from implicit widths, so hiding an item cannot feed back into its own test.
    readonly property real gap: titleRow.spacing
    readonly property real minimumTitle: FaifoTheme.px(80, FaifoTheme.zoom)
    // The row layout rounds every item to whole pixels, so a fit needs that much to spare.
    readonly property real slack: FaifoTheme.px(8, FaifoTheme.zoom)
    readonly property bool fullWorktree: titleRow.width >= minimumTitle + gap + scopeChip.labelWidth + slack
    readonly property int actionCount: (agentHost.compactMode ? 0 : 1) + (agentHost.compactWindow ? 0 : 1) + (agentHost.compactMode || agentHost.compactWindow ? 0 : 4)
    readonly property real fullActionsWidth: actionCount * atlasButton.implicitWidth + Math.max(0, actionCount - 1) * headerActions.spacing
    // In the menu layout the window buttons take the right end too, so a narrow header gives up
    // more than the title: the view switch keeps its icons, then the pane actions leave from the
    // right (the menus have them), then the title and worktree. Widths are computed, not read
    // from what is shown, so none of this feeds back into its own test.
    readonly property var segmentStyle: FaifoTheme.segmentRecipe(FaifoTheme.dark, FaifoTheme.zoom, false, false, true, false)
    readonly property real iconSwitchWidth: 2 * viewSwitch.recipe.padding + 2 * viewSwitch.recipe.spacing + 3 * (segmentStyle.iconSize + 2 * segmentStyle.paddingInline)
    readonly property real textSwitchWidth: iconSwitchWidth + 3 * segmentStyle.iconGap + switchLabels.advanceWidth
    readonly property real room: width - contentStart - trailing - FaifoTheme.px(18, FaifoTheme.zoom)
    readonly property int paneActions: agentHost.compactWindow ? 0 : agentHost.compactMode ? 1 : 4
    readonly property bool iconOnlySwitch: menuLayout && viewSwitch.visible && room < textSwitchWidth + FaifoTheme.px(12, FaifoTheme.zoom) + paneActions * (atlasButton.implicitWidth + headerActions.spacing) + (header.hasScopeChip ? scopeChip.iconWidth + gap : 0)
    readonly property int fittingActions: !menuLayout ? paneActions : Math.floor((room - (viewSwitch.visible ? (iconOnlySwitch ? iconSwitchWidth : textSwitchWidth) + FaifoTheme.px(12, FaifoTheme.zoom) : 0)) / (atlasButton.implicitWidth + headerActions.spacing))
    TextMetrics {
        id: switchLabels
        font.family: FaifoTheme.fontFamily
        font.pixelSize: header.segmentStyle.fontPixels
        text: viewSwitch.options.join("")
    }
    readonly property bool globalActions: agentHost.compactWindow || !iconOnlySwitch && width - titleRow.anchors.leftMargin - fullActionsWidth - headerActions.anchors.rightMargin - titleRow.anchors.rightMargin >= (header.hasScopeChip ? scopeChip.iconWidth + gap : 0) + minimumTitle + gap
    readonly property string scopeLabel: scopeLocked
            ? (leaderBranch.length > 0
               ? "The team leader works on " + leaderBranch + ", its own copy of " + integrationBranch
                 + (scopeBranch === leaderBranch ? "" : ". Current checkout: " + scopeBranch)
               : "Team leaders use the team’s integration branch: " + integrationBranch
                 + (scopeBranch === integrationBranch ? "" : ". Current checkout: " + scopeBranch))
            : (agentHost.repositoryName || "Repository") + " · " + scopeBranch

    // How the conversation lays out its content (the mock's Git | Editor | Chat); each
    // conversation keeps its own choice. The compact window always shows the chat.
    Kit.FaifoSegmentedControl {
        id: viewSwitch
        objectName: "conversationViewSwitch"
        visible: agentHost.conversationViewsEnabled && !agentHost.compactWindow && !agentHost.compactMode
        x: header.contentStart - FaifoTheme.px(6, FaifoTheme.zoom)
        anchors.verticalCenter: parent.verticalCenter
        options: ["Git", "Editor", "Chat"]
        icons: ["branch", "code", "chat"]
        iconOnly: header.iconOnlySwitch
        currentIndex: header.conversationViewIndex
        // The shell decides (a compact window keeps the chat); select() replaced the binding.
        onActivated: index => {
            agentHost.requestConversationView(header.conversationViews[index]);
            currentIndex = Qt.binding(() => header.conversationViewIndex);
        }
        Accessible.name: "Conversation view"
        HeaderTip {
            windowed: header.windowPopups
            visible: viewSwitch.hovered
            text: "Git: changes and their diff. Editor: files and content. Both keep the conversation on the right. Chat: the conversation in the middle, content on the right."
        }
    }

    // One compact row: title and worktree scope on the left, icon actions on the right.
    RowLayout {
        id: titleRow
        anchors.left: parent.left
        anchors.right: headerActions.left
        anchors.leftMargin: header.contentStart + header.switchRoom
        anchors.rightMargin: FaifoTheme.px(8, FaifoTheme.zoom)
        anchors.verticalCenter: parent.verticalCenter
        spacing: FaifoTheme.px(8, FaifoTheme.zoom)
        visible: !header.menuLayout || width >= (header.hasScopeChip ? scopeChip.iconWidth + 2 * spacing : 0)

        Text {
            id: conversationTitle
            objectName: "conversationTitle"
            // Everything else at its narrowest, each with its spacing; the trailing filler adds one more.
            Layout.maximumWidth: Math.max(0, Math.min(header.maximumTitleWidth, titleRow.width - (header.hasScopeChip ? scopeChip.Layout.minimumWidth + titleRow.spacing : 0) - titleRow.spacing))
            text: agentHost.sessionTitle
            color: FaifoTheme.t.textMain
            elide: Text.ElideRight
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.markdownRecipe(FaifoTheme.dark, FaifoTheme.zoom).bodyPixels
            font.weight: Font.Medium
            Accessible.role: Accessible.Heading
            Accessible.name: text
        }
        // The mock's worktree FaifoButton (Secondary, Small): the branch, with the repository in its tooltip.
        Rectangle {
            id: scopeChip
            objectName: "workspaceScopeChip"
            readonly property var recipe: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Small, scopeMouse.containsMouse, scopeMouse.pressed, true, activeFocus)
            readonly property real chevronWidth: header.scopeLocked ? 0 : recipe.spacing + scopeChevron.implicitWidth
            readonly property real chrome: 2 * recipe.paddingInline + recipe.iconSize + recipe.spacing + chevronWidth
            visible: header.hasScopeChip
            // Measure the unelided text independently of the allocated chip width.
            readonly property real fullWidth: scopeText.implicitWidth + chrome
            // As wide as the branch name, at most 200 points; a longer name elides in the middle.
            readonly property real labelWidth: Math.min(fullWidth, FaifoTheme.px(200, FaifoTheme.zoom))
            // The mock's narrow step: the icon and the chevron, the branch in the tooltip.
            readonly property real iconWidth: 2 * recipe.paddingInline + recipe.iconSize + chevronWidth
            readonly property bool iconOnly: !header.fullWorktree
            implicitWidth: iconOnly ? iconWidth : labelWidth
            Layout.preferredHeight: recipe.height
            // The title elides before the chip gives up any of its width.
            Layout.preferredWidth: implicitWidth
            Layout.minimumWidth: implicitWidth
            Layout.maximumWidth: implicitWidth
            radius: recipe.radius
            color: recipe.background
            border.width: 1
            border.color: recipe.focusRing.a > 0 ? recipe.focusRing : recipe.border
            opacity: recipe.opacity
            clip: true
            Row {
                id: scopeRow
                anchors.left: parent.left
                anchors.leftMargin: scopeChip.recipe.paddingInline
                anchors.verticalCenter: parent.verticalCenter
                spacing: scopeChip.recipe.spacing
                FaifoIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    width: scopeChip.recipe.iconSize
                    height: scopeChip.recipe.iconSize
                    name: "branch"
                    color: scopeChip.recipe.text
                    box: scopeChip.recipe.iconSize
                }
                Text {
                    id: scopeText
                    objectName: "workspaceScopeLabel"
                    visible: !scopeChip.iconOnly
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(implicitWidth, Math.max(0, scopeChip.width - scopeChip.chrome))
                    text: header.scopeBranch
                    color: scopeChip.recipe.text
                    elide: Text.ElideMiddle
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: scopeChip.recipe.fontPixels
                    font.weight: scopeChip.recipe.fontWeight
                }
                Text {
                    id: scopeChevron
                    visible: !header.scopeLocked
                    anchors.verticalCenter: parent.verticalCenter
                    text: "\u25BE"
                    color: scopeChip.recipe.text
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: scopeChip.recipe.fontPixels
                }
            }
            MouseArea {
                id: scopeMouse
                anchors.fill: parent
                hoverEnabled: true
                acceptedButtons: header.scopeLocked ? Qt.NoButton : Qt.LeftButton
                cursorShape: header.scopeLocked ? Qt.ArrowCursor : Qt.PointingHandCursor
                onClicked: agentHost.requestExecutionWorktree()
            }
            HeaderTip {
                objectName: "ketToolTip"
                windowed: header.windowPopups
                visible: scopeMouse.containsMouse
                text: header.scopeLabel
            }
            Accessible.role: header.scopeLocked ? Accessible.StaticText : Accessible.Button
            Accessible.name: header.scopeLocked ? header.scopeBranch : "Choose Files and Source Control worktree"
            Accessible.description: header.scopeLabel
            Accessible.onPressAction: {
                if (!header.scopeLocked)
                    agentHost.requestExecutionWorktree();
            }
        }
        Item {
            Layout.fillWidth: true
        }
    }

    Row {
        id: headerActions
        anchors.right: parent.right
        anchors.rightMargin: FaifoTheme.px(10, FaifoTheme.zoom) + header.trailing
        anchors.verticalCenter: parent.verticalCenter
        spacing: FaifoTheme.px(2, FaifoTheme.zoom)

        HeaderIconButton {
            objectName: "headerCompactWindowButton"
            windowPopups: header.windowPopups
            visible: !agentHost.compactMode && header.globalActions
            iconName: agentHost.compactWindow ? "fullscreen" : "panel-left"
            text: agentHost.compactWindow ? "Leave compact window" : "Compact window"
            onClicked: agentHost.requestCompactWindow()
        }
        HeaderIconButton {
            objectName: "headerNewConversationButton"
            windowPopups: header.windowPopups
            visible: !agentHost.compactMode && !agentHost.compactWindow && header.globalActions
            iconName: "compose"
            text: "New conversation"
            onClicked: agentHost.requestNewSession()
        }
        HeaderIconButton {
            id: atlasButton
            objectName: "headerAtlasButton"
            windowPopups: header.windowPopups
            visible: !agentHost.compactWindow && header.fittingActions >= 1
            iconName: "layers"
            text: agentHost.atlasRunningCount > 0 ? "Atlases, " + agentHost.atlasRunningCount + " running across worktrees" : "Atlases"
            onClicked: agentHost.requestProductNavigation("atlas")
            Text {
                objectName: "headerAtlasRunningBadge"
                visible: agentHost.atlasRunningCount > 0
                anchors.right: parent.right
                anchors.top: parent.top
                text: agentHost.atlasRunningCount
                color: FaifoTheme.t.accent
                font.pixelSize: FaifoTheme.dayDividerRecipe(FaifoTheme.dark, FaifoTheme.zoom).fontPixels
            }
        }
        HeaderIconButton {
            objectName: "headerChangesButton"
            windowPopups: header.windowPopups
            visible: !agentHost.compactMode && !agentHost.compactWindow && header.fittingActions >= 2
            iconName: "compare"
            text: "Changes"
            onClicked: agentHost.requestChanges()
        }
        HeaderIconButton {
            objectName: "headerTerminalButton"
            windowPopups: header.windowPopups
            visible: !agentHost.compactMode && !agentHost.compactWindow && header.fittingActions >= 3
            iconName: "terminal"
            text: "Open terminal"
            onClicked: agentHost.requestTerminal()
        }
        HeaderIconButton {
            objectName: "headerPullRequestsButton"
            windowPopups: header.windowPopups
            visible: !agentHost.compactMode && !agentHost.compactWindow && header.fittingActions >= 4
            iconName: "pull-request"
            text: "Pull requests"
            Accessible.name: agentHost.openPullRequests ? "Pull requests, has open pull requests" : text
            onClicked: agentHost.requestPullRequests()
            Rectangle {
                objectName: "headerPullRequestsDot"
                visible: agentHost.openPullRequests
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: FaifoTheme.px(3, FaifoTheme.zoom)
                width: FaifoTheme.px(6, FaifoTheme.zoom)
                height: width
                radius: width / 2
                color: FaifoTheme.t.accentText
                Accessible.ignored: true
            }
        }
    }

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: FaifoTheme.t.panelBorder
    }
}
