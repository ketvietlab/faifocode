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
    readonly property real inset: !leading ? 0 : sidebarToggle.visible ? sidebarToggle.x + sidebarToggle.width : buttonsRight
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

    // In the same place as the sidebar's own toggle (TitleBand::toggleLeft), so it stays put
    // when the sidebar hides.
    HeaderIconButton {
        id: sidebarToggle
        objectName: "headerSidebarToggle"
        windowPopups: header.windowPopups
        visible: header.leading && !!header.titleBand.toggle
        x: header.buttonsRight > 0 ? header.buttonsRight + FaifoTheme.px(10, FaifoTheme.zoom) : FaifoTheme.px(8, FaifoTheme.zoom)
        anchors.verticalCenter: parent.verticalCenter
        iconName: "panel-left"
        text: header.titleBand.sidebarOpen === false ? "Show sidebar" : "Hide sidebar"
        onClicked: agentHost.requestTitleBand("toggle-sidebar")
    }

    readonly property var selectedConversation: {
        for (const conversation of agentHost.conversations || [])
            if (conversation.active)
                return conversation;
        return ({});
    }
    // ADR 0114 (#467): a member's role, set by its team; it cannot be edited here.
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
    readonly property string scopeBranch: agentHost.executionBranch || selectedWorktree.branch || "workspace"
    // The header gives way from the right as it narrows, in the mock's order: a member's role
    // first, then the Reviewer label, then the title and the worktree elide, then the
    // worktree keeps only its icon, then the number leaves (the sidebar shows it), then Compact
    // window and New conversation (the sidebar and the menus have both). Each step is measured
    // from implicit widths, so hiding an item cannot feed back into its own test.
    readonly property real gap: titleRow.spacing
    readonly property real numberWidth: conversationNumber.number.length > 0 ? conversationNumber.implicitWidth + gap : 0
    readonly property real fixedWidth: numberWidth + Math.min(conversationTitle.implicitWidth, maximumTitleWidth) + gap + (scopeChip.visible ? scopeChip.fullWidth + gap : 0)
    readonly property real minimumTitle: FaifoTheme.px(80, FaifoTheme.zoom)
    // What the row needs besides the worktree with the title at its minimum.
    readonly property real narrowWidth: numberWidth + minimumTitle + gap + (reviewerButton.visible ? collapsedReviewerProbe.implicitWidth + gap : 0) + slack
    readonly property bool fullWorktree: titleRow.width >= narrowWidth + Math.min(scopeChip.fullWidth, minimumTitle) + gap
    readonly property bool showNumber: titleRow.width >= narrowWidth + scopeChip.iconWidth + gap
    // The row layout rounds every item to whole pixels, so a fit needs that much to spare.
    readonly property real slack: FaifoTheme.px(8, FaifoTheme.zoom)
    readonly property bool fullReviewer: titleRow.width >= fixedWidth + reviewerProbe.implicitWidth + gap + slack
    readonly property bool showRole: teamRole !== null && (!reviewerButton.visible || fullReviewer) && titleRow.width >= fixedWidth + (reviewerButton.visible ? reviewerProbe.implicitWidth + gap : 0) + roleChip.implicitWidth + gap + slack
    readonly property int actionCount: (agentHost.compactMode ? 0 : 1) + (agentHost.compactWindow ? 0 : 1) + (agentHost.compactMode || agentHost.compactWindow ? 0 : 4)
    readonly property real fullActionsWidth: actionCount * atlasButton.implicitWidth + Math.max(0, actionCount - 1) * headerActions.spacing
    readonly property bool globalActions: agentHost.compactWindow || width - titleRow.anchors.leftMargin - fullActionsWidth - headerActions.anchors.rightMargin - titleRow.anchors.rightMargin >= (scopeChip.visible ? scopeChip.iconWidth + gap : 0) + minimumTitle + (reviewerButton.visible ? collapsedReviewerProbe.implicitWidth + gap : 0) + gap
    // "Claude · Opus 5.5": the provider and its default model, when the catalog has it.
    function reviewerTitle(provider, title) {
        for (let model of agentHost.models)
            if (model.provider === provider && model.isDefault)
                return title + " · " + (model.displayName || model.model)
        return title
    }
    readonly property string scopeLabel: scopeLocked
            ? "Team leaders use the team’s integration branch: " + integrationBranch
              + (scopeBranch === integrationBranch ? "" : ". Current checkout: " + scopeBranch)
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

        Text {
            id: conversationNumber
            objectName: "conversationNumber"
            // ADR 0027: the number other conversations use to address this one.
            readonly property string number: {
                const conversations = agentHost.conversations || [];
                for (let index = 0; index < conversations.length; ++index) {
                    if (conversations[index].active)
                        return conversations[index].number || "";
                }
                return "";
            }
            visible: number.length > 0 && (agentHost.compactWindow || header.showNumber)
            // Jay's choice for agent references, as in the mock's header and the sidebar.
            text: "@agent/" + number
            color: FaifoTheme.t.textMuted
            font.family: agentHost.monoFontFamily
            font.pixelSize: FaifoTheme.px(14, FaifoTheme.zoom)
            Accessible.name: "Conversation number " + number
        }
        Text {
            id: conversationTitle
            objectName: "conversationTitle"
            // Everything else at its narrowest, each with its spacing; the trailing filler adds one more.
            Layout.maximumWidth: Math.max(0, Math.min(header.maximumTitleWidth, titleRow.width - (scopeChip.visible ? scopeChip.Layout.minimumWidth + titleRow.spacing : 0) - (reviewerButton.visible ? reviewerButton.implicitWidth + titleRow.spacing : 0) - (conversationNumber.visible ? conversationNumber.implicitWidth + titleRow.spacing : 0) - (roleChip.visible ? roleChip.implicitWidth + titleRow.spacing : 0) - titleRow.spacing))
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
            visible: !agentHost.compactWindow
            // Measure the unelided text independently of the allocated chip width.
            readonly property real fullWidth: scopeText.implicitWidth + chrome
            // The mock's narrow step: the icon and the chevron, the branch in the tooltip.
            readonly property real iconWidth: 2 * recipe.paddingInline + recipe.iconSize + chevronWidth
            readonly property bool iconOnly: !header.fullWorktree
            implicitWidth: iconOnly ? iconWidth : fullWidth
            Layout.preferredHeight: recipe.height
            Layout.preferredWidth: implicitWidth
            // Shrinks (its label elides) before the title and Reviewer button run out of room.
            Layout.fillWidth: true
            Layout.maximumWidth: implicitWidth
            Layout.minimumWidth: Math.min(implicitWidth, header.minimumTitle)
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
        Kit.FaifoButton {
            id: reviewerButton
            objectName: "headerReviewerButton"
            // ADR 0067: the conversation that reviews each finished turn and replies here.
            readonly property var assigned: agentHost.reviewerState.reviewer || null
            readonly property string name: assigned ? "@agent/" + assigned.number : ""
            readonly property bool full: header.fullReviewer
            readonly property string fullText: (name ? "Reviewer · " + name : "Reviewer") + "  ▾"
            readonly property string detail: "An agent reviews each finished turn and replies to this conversation. Reviewers never merge."
            // The team's reviewer reviews a member's tasks (#460); its room goes to the title.
            visible: !agentHost.compactWindow && agentHost.reviewerState.available === true && !header.teamRole
            enabled: agentHost.reviewerState.pending !== true
            controlSize: Kit.FaifoTheme.ControlSize.Small
            variant: assigned ? Kit.FaifoTheme.ButtonVariant.Secondary : Kit.FaifoTheme.ButtonVariant.Ghost
            iconName: "eye"
            text: full ? fullText : "▾"
            onClicked: header.openReviewerMenu()
            HeaderTip {
                objectName: "reviewerToolTip"
                windowed: header.windowPopups
                visible: reviewerButton.hovered && !reviewerMenu.visible
                text: agentHost.reviewerState.error ? agentHost.reviewerState.error : (reviewerButton.full ? "" : (reviewerButton.assigned ? "Reviewer: " + reviewerButton.name + ". " : "Reviewer. ")) + reviewerButton.detail
            }
            Accessible.name: assigned ? "Reviewer: " + name : "Reviewer"
            Accessible.description: detail
        }
        Kit.FaifoTag {
            id: roleChip
            objectName: "conversationRoleTag"
            visible: header.showRole
            text: header.teamRole ? header.teamRole.label : ""
            tagColor: (header.teamRole && header.teamRole.color) || FaifoTheme.t.accent
            maxWidth: FaifoTheme.px(100, FaifoTheme.zoom)
            locked: true
            filterable: false
            // The role opens its team's page; the kit never clicks a locked tag itself.
            Accessible.role: Accessible.Button
            Accessible.description: header.teamRole ? header.teamRole.label + " of " + header.teamRole.team_name + ". Opens the team." : ""
            Accessible.onPressAction: if (header.teamRole) agentHost.requestTeam(header.teamRole.team_id)
            MouseArea {
                id: roleMouse
                objectName: "conversationRoleTagArea"
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: if (header.teamRole) agentHost.requestTeam(header.teamRole.team_id)
            }
            HeaderTip {
                objectName: "roleTagToolTip"
                windowed: header.windowPopups
                visible: roleMouse.containsMouse
                text: header.teamRole ? header.teamRole.label + " of " + header.teamRole.team_name : ""
            }
        }
        Item {
            Layout.fillWidth: true
        }
    }

    Row {
        id: headerActions
        anchors.right: parent.right
        anchors.rightMargin: FaifoTheme.px(10, FaifoTheme.zoom)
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
            visible: !agentHost.compactWindow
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
            visible: !agentHost.compactMode && !agentHost.compactWindow
            iconName: "compare"
            text: "Changes"
            onClicked: agentHost.requestChanges()
        }
        HeaderIconButton {
            objectName: "headerTerminalButton"
            windowPopups: header.windowPopups
            visible: !agentHost.compactMode && !agentHost.compactWindow
            iconName: "terminal"
            text: "Open terminal"
            onClicked: agentHost.requestTerminal()
        }
        HeaderIconButton {
            objectName: "headerWorkReportButton"
            windowPopups: header.windowPopups
            visible: !agentHost.compactMode && !agentHost.compactWindow
            iconName: "view-list"
            text: "Work report"
            onClicked: agentHost.requestWorkReport()
        }
    }

    // Off-screen measure of the full Reviewer button.
    Kit.FaifoButton {
        id: reviewerProbe
        visible: false
        controlSize: Kit.FaifoTheme.ControlSize.Small
        iconName: "eye"
        text: reviewerButton.fullText
    }

    Kit.FaifoButton {
        id: collapsedReviewerProbe
        visible: false
        controlSize: Kit.FaifoTheme.ControlSize.Small
        iconName: "eye"
        text: "▾"
    }

    function openReviewerMenu() {
        reviewerMenu.candidates = agentHost.reviewerCandidates();
        reviewerMenu.popup(reviewerButton, 0, reviewerButton.height);
    }

    Kit.FaifoMenu {
        id: reviewerMenu
        objectName: "reviewerMenu"
        popupType: header.windowPopups ? T.Popup.Window : T.Popup.Item
        property var candidates: []
        readonly property string assignedNumber: reviewerButton.assigned ? String(reviewerButton.assigned.number) : ""
        // Checks are set on every open: triggering a checkable item replaces a binding.
        onAboutToShow: {
            noReviewerItem.checked = assignedNumber.length === 0;
            for (let index = 0; index < count; ++index) {
                const item = itemAt(index);
                if (item && item.reviewerNumber)
                    item.checked = item.reviewerNumber === assignedNumber;
            }
        }
        Kit.FaifoMenuItem {
            id: noReviewerItem
            objectName: "noReviewerItem"
            text: "No reviewer"
            description: "Turns finish without a review"
            checkable: true
            onTriggered: agentHost.chooseReviewer("", "")
        }
        Kit.FaifoMenuSection {
            text: "New review agent"
        }
        // As the mock, each provider names the model a new reviewer starts with: the
        // provider's default, which the daemon uses.
        Kit.FaifoMenuItem {
            objectName: "newClaudeReviewerItem"
            text: header.reviewerTitle("claude", "Claude")
            description: "Starts a reviewer in this worktree, read only"
            iconName: "bot"
            onTriggered: agentHost.chooseReviewer("", "claude")
        }
        // ketplus#295: Codex reviews only with Full access, and a new reviewer starts read only,
        // so a new Codex reviewer is listed but cannot be chosen; pick a Codex conversation with
        // Full access below.
        Kit.FaifoMenuItem {
            objectName: "newCodexReviewerItem"
            text: header.reviewerTitle("codex", "Codex")
            description: "Codex can review only with Full access. Choose a Codex conversation with Full access below."
            iconName: "bot"
            enabled: false
        }
        Kit.FaifoMenuSection {
            text: "Existing conversation"
        }
        // Appended in order after the section: a Repeater inside a Menu misplaces its items.
        Instantiator {
            model: reviewerMenu.candidates.length > 0 ? reviewerMenu.candidates : [
                {
                    number: "",
                    title: "No other Claude or Codex conversation"
                }
            ]
            onObjectAdded: (index, object) => reviewerMenu.addItem(object)
            onObjectRemoved: (index, object) => reviewerMenu.removeItem(object)
            Kit.FaifoMenuItem {
                required property var modelData
                readonly property string reviewerNumber: String(modelData.number)
                objectName: "existingReviewerItem_" + reviewerNumber
                enabled: reviewerNumber.length > 0 && modelData.enabled !== false
                text: modelData.title
                description: reviewerNumber.length > 0 ? ["@agent/" + reviewerNumber, modelData.worktree, modelData.reason].filter(part => part).join(" · ") : ""
                iconName: "chat"
                checkable: reviewerNumber.length > 0
                onTriggered: agentHost.chooseReviewer(reviewerNumber, "")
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
