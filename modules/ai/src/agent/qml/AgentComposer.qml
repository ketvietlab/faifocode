import Faifo
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo as Kit

// Product composition of the kit recipe retains IME, attachment-only sends,
// steering, persisted drafts and the existing skill/command completion contracts.
Item {
    id: area
    required property var workspace
    required property var modelPopup
    required property var imagePreview
    required property var usageLimitsPopover
    readonly property var root: workspace
    property alias prompt: prompt
    property alias permissionMenu: permissionMenu
    property alias skillsPopup: skillsPopup
    property alias modelButton: modelButton
    property alias usageRingButton: usageRingButton
    Layout.fillWidth: true
    // As ket's FaifoComposer: the focus ring surrounds the card, inside the composer's own box.
    Layout.preferredHeight: composer.height + 2 * composer.recipe.ringWidth + composerFooter.height + FaifoTheme.px(16, FaifoTheme.zoom)

    Rectangle {
        id: composer
        readonly property var recipe: Kit.FaifoTheme.composerRecipe(Kit.FaifoTheme.dark, Kit.FaifoTheme.zoom, prompt.activeFocus)
        objectName: "agentComposer"
        readonly property bool compactControls: width < FaifoTheme.px(520, FaifoTheme.zoom)
        // The narrowest column beside the Editor: the row's menus also give up their arrows.
        readonly property bool tightControls: width < FaifoTheme.px(232, FaifoTheme.zoom)
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: recipe.ringWidth
        width: Math.min(parent.width - FaifoTheme.px(48, FaifoTheme.zoom), root.conversationColumnWidth) - 2 * recipe.ringWidth
        height: composerColumn.implicitHeight + 2 * (recipe.padding + 1)
        radius: recipe.radius
        color: recipe.background
        border.width: 1
        border.color: recipe.border
        Rectangle {
            z: -1
            anchors.fill: parent
            anchors.margins: -composer.recipe.ringWidth
            radius: composer.radius + composer.recipe.ringWidth
            color: composer.recipe.ring
        }
        Kit.FaifoShadow {
            z: -2
            anchors.fill: parent
            visible: composer.recipe.ring.a === 0
            radius: composer.recipe.radius
            shadowX: composer.recipe.shadowX
            shadowY: composer.recipe.shadowY
            shadowBlur: composer.recipe.shadowBlur
            shadowSpread: composer.recipe.shadowSpread
            shadowColor: composer.recipe.shadowColor
        }

        DropArea {
            anchors.fill: parent
            onDropped: function (drop) {
                if (drop.hasUrls) {
                    let paths = [];
                    for (let url of drop.urls)
                        paths.push(url.toString());
                    agentHost.addAttachments(paths);
                    drop.acceptProposedAction();
                }
            }
        }
        ColumnLayout {
            id: composerColumn
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: composer.recipe.padding + 1
            spacing: 0

            Flow {
                Layout.fillWidth: true
                Layout.preferredHeight: childrenRect.height
                visible: agentHost.attachments.length > 0
                Layout.bottomMargin: visible ? FaifoTheme.px(8, FaifoTheme.zoom) : 0
                spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                Repeater {
                    model: agentHost.attachments
                    AgentAttachmentChip {
                        workspace: area.workspace
                        imagePreview: area.imagePreview
                    }
                }
            }

            // Images on their way to a remote host, or why the message did not go.
            RowLayout {
                id: imageSendRow
                readonly property var state: agentHost.imageSend
                Layout.fillWidth: true
                Layout.bottomMargin: visible ? FaifoTheme.px(8, FaifoTheme.zoom) : 0
                visible: !!state.active || !!state.error
                spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                Text {
                    objectName: "imageSendStatus"
                    Layout.fillWidth: true
                    text: imageSendRow.state.error ? imageSendRow.state.error
                          : imageSendRow.state.phase === "submitting" ? "Sending message…"
                          : "Sending images to this machine… " + Math.round((imageSendRow.state.progress || 0) * 100) + "%"
                    wrapMode: Text.Wrap
                    color: imageSendRow.state.error ? FaifoTheme.t.danger : FaifoTheme.t.textMuted
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.px(12, FaifoTheme.zoom)
                    Accessible.role: imageSendRow.state.error ? Accessible.AlertMessage : Accessible.StaticText
                    Accessible.name: text
                }
                Kit.FaifoButton {
                    objectName: "imageSendCancel"
                    visible: imageSendRow.state.phase === "uploading"
                    text: "Cancel"
                    variant: Kit.FaifoTheme.ButtonVariant.Ghost
                    controlSize: Kit.FaifoTheme.ControlSize.Small
                    onClicked: agentHost.imageSendCancelRequested()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 0
                Basic.ScrollView {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(composer.recipe.maxLines * Math.floor(composer.recipe.textPixels * composer.recipe.lineHeight), Math.max(composer.recipe.minInputHeight, prompt.implicitHeight))
                    clip: true
                    Basic.TextArea {
                        id: prompt
                        objectName: "agentPrompt"
                        leftPadding: composer.recipe.textPaddingInline
                        rightPadding: composer.recipe.textPaddingInline
                        topPadding: composer.recipe.textPaddingBlock - leadingShift
                        bottomPadding: composer.recipe.textPaddingBlock + leadingShift
                        // As in the mock's composer: a new conversation asks what to build, later turns name the provider.
                        property string hint: agentHost.presentationState.folder === "missing" ? "Continue in the main worktree…"
                                              : root.copilotUnavailable ? root.providerTitle(root.selectedProvider) + " is unavailable on this FaifoEngine. Choose another provider…"
                                              : root.providerBlocked ? "Write your message now; it sends once " + root.providerTitle(root.selectedProvider) + " is set up"
                                              : agentHost.composerHint !== "" ? agentHost.composerHint
                                              : root.messageCount === 0 ? "Describe what you want to build…"
                                              : "Message " + root.providerTitle(root.selectedProvider) + "…"
                        // Drafting must remain available even while the
                        // transport reconnects; submission is gated separately.
                        enabled: true
                        color: composer.recipe.text
                        placeholderTextColor: composer.recipe.placeholder
                        selectionColor: FaifoTheme.t.accentMuted
                        selectedTextColor: FaifoTheme.t.textMain
                        wrapMode: TextArea.Wrap
                        background: null
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: composer.recipe.textPixels
                        Text {
                            id: composerPlaceholder
                            objectName: "composerPlaceholder"
                            x: prompt.leftPadding
                            width: prompt.width - prompt.leftPadding - prompt.rightPadding
                            text: prompt.hint
                            color: composer.recipe.placeholder
                            font: prompt.font
                            elide: Text.ElideRight
                            visible: !prompt.length && !prompt.preeditText
                        }
                        property real leadingShift: 0
                        property string lastObservedText: ""
                        onTextChanged: {
                            // QTextDocument formatting also emits textChanged.
                            // Save/reformat only after an actual text edit.
                            if (text === lastObservedText)
                                return;
                            lastObservedText = text;
                            root.scheduleDraftSave();
                            composerLineHeightTimer.restart();
                        }
                        onFontChanged: composerLineHeightTimer.restart()
                        onWidthChanged: composerLineHeightTimer.restart()
                        Component.onCompleted: composerLineHeightTimer.restart()
                        Timer {
                            id: composerLineHeightTimer
                            objectName: "composerLineHeightTimer"
                            interval: 0
                            onTriggered: {
                                agentHost.formatComposerDocument(prompt.textDocument, prompt.font.pixelSize);
                                const line = prompt.positionToRectangle(0);
                                const lineBox = Math.floor(prompt.font.pixelSize * composer.recipe.lineHeight);
                                prompt.leadingShift = line.y - prompt.topPadding - (lineBox - line.height) / 2;
                                composerPlaceholder.y = prompt.positionToRectangle(0).y;
                            }
                        }
                        Keys.onPressed: function (event) {
                            if (event.matches(StandardKey.Paste) && agentHost.pasteClipboardImage()) {
                                event.accepted = true;
                                return;
                            }
                            if (root.visibleSkillSuggestions.length > 0) {
                                if (event.key === Qt.Key_Down) {
                                    root.selectedSkillSuggestion = Math.min(root.visibleSkillSuggestions.length - 1, root.selectedSkillSuggestion + 1);
                                    event.accepted = true;
                                    return;
                                }
                                if (event.key === Qt.Key_Up) {
                                    root.selectedSkillSuggestion = Math.max(0, root.selectedSkillSuggestion - 1);
                                    event.accepted = true;
                                    return;
                                }
                                if (event.key === Qt.Key_Tab || event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                                    const index = Math.min(root.selectedSkillSuggestion, root.visibleSkillSuggestions.length - 1);
                                    root.applySkillSuggestion(root.visibleSkillSuggestions[index]);
                                    event.accepted = true;
                                    return;
                                }
                            }
                            if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && !(event.modifiers & Qt.ShiftModifier) && !prompt.inputMethodComposing) {
                                root.submitCurrentPrompt();
                                event.accepted = true;
                            }
                        }
                    }
                }
                AgentComposerAction {
                    id: stopButton
                    objectName: "stopButton"
                    stop: true
                    visible: agentHost.sessionRunning && !prompt.text.trim().length && !agentHost.attachments.length
                    text: "Stop turn"
                    onClicked: agentHost.stopAgent()
                }
                AgentComposerAction {
                    id: sendButton
                    objectName: "sendButton"
                    visible: !stopButton.visible
                    enabled: agentHost.agentAvailable && !agentHost.unsentTurn.id && !agentHost.steeringPending && !agentHost.imageSend.active && !root.copilotUnavailable && (prompt.text.trim().length > 0 || agentHost.attachments.length > 0)
                    text: agentHost.sessionRunning ? "Steer current turn" : "Send message"
                    onClicked: root.submitCurrentPrompt()
                }
            }
        }
    }

    // Suggestion popovers float above the composer so the transcript never moves.
    Rectangle {
        id: slashPalette
        objectName: "slashPalette"
        anchors.left: composer.left
        anchors.right: composer.right
        anchors.bottom: composer.top
        anchors.bottomMargin: FaifoTheme.px(6, FaifoTheme.zoom)
        z: 20
        height: slashCommandList.implicitHeight + FaifoTheme.px(8, FaifoTheme.zoom)
        visible: root.visibleSlashCommands.length > 0 && !agentHost.sessionRunning
        radius: FaifoTheme.px(12, FaifoTheme.zoom)
        color: FaifoTheme.t.surfaceRaised
        border.width: 1
        border.color: FaifoTheme.t.borderStrong
        Column {
            id: slashCommandList
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.margins: FaifoTheme.px(4, FaifoTheme.zoom)
            spacing: FaifoTheme.px(2, FaifoTheme.zoom)
            Repeater {
                model: root.visibleSlashCommands
                Basic.ItemDelegate {
                    required property var modelData
                    width: slashCommandList.width
                    height: FaifoTheme.px(42, FaifoTheme.zoom)
                    padding: FaifoTheme.px(8, FaifoTheme.zoom)
                    contentItem: RowLayout {
                        spacing: FaifoTheme.px(10, FaifoTheme.zoom)
                        Text {
                            text: modelData.label
                            color: FaifoTheme.t.textMain
                            font.family: agentHost.monoFontFamily
                            font.pixelSize: FaifoTheme.markdownRecipe(FaifoTheme.dark, FaifoTheme.zoom).bodyPixels
                            Layout.preferredWidth: FaifoTheme.px(92, FaifoTheme.zoom)
                            verticalAlignment: Text.AlignVCenter
                        }
                        Text {
                            text: modelData.description
                            color: FaifoTheme.t.textMuted
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                    background: Rectangle {
                        radius: FaifoTheme.px(8, FaifoTheme.zoom)
                        color: parent.hovered ? FaifoTheme.t.interactiveActive : "transparent"
                    }
                    onClicked: root.applySlashCommand(modelData)
                }
            }
        }
    }

    Rectangle {
        id: skillMentionPalette
        objectName: "skillMentionPalette"
        anchors.left: composer.left
        anchors.right: composer.right
        anchors.bottom: composer.top
        anchors.bottomMargin: FaifoTheme.px(6, FaifoTheme.zoom)
        z: 20
        height: Math.min(FaifoTheme.px(360, FaifoTheme.zoom), skillSuggestionList.contentHeight + FaifoTheme.px(8, FaifoTheme.zoom))
        visible: root.visibleSkillSuggestions.length > 0
        radius: FaifoTheme.px(12, FaifoTheme.zoom)
        color: FaifoTheme.t.surfaceRaised
        border.width: 1
        border.color: FaifoTheme.t.borderStrong

        ListView {
            id: skillSuggestionList
            objectName: "skillSuggestionList"
            anchors.fill: parent
            anchors.margins: FaifoTheme.px(4, FaifoTheme.zoom)
            clip: true
            spacing: FaifoTheme.px(2, FaifoTheme.zoom)
            model: root.visibleSkillSuggestions
            currentIndex: Math.min(root.selectedSkillSuggestion, Math.max(0, count - 1))

            delegate: Basic.ItemDelegate {
                id: suggestionRow
                required property var modelData
                required property int index
                readonly property bool fileEntry: modelData.kind === "file"
                width: skillSuggestionList.width
                // A file shows its worktree path, then whether it is a file or folder.
                height: FaifoTheme.px(46, FaifoTheme.zoom)
                padding: FaifoTheme.px(8, FaifoTheme.zoom)
                highlighted: index === skillSuggestionList.currentIndex
                contentItem: Item {
                    ColumnLayout {
                        objectName: "fileMentionSuggestion"
                        anchors.fill: parent
                        visible: suggestionRow.fileEntry
                        spacing: 1
                        Text {
                            objectName: "fileMentionPath"
                            Layout.fillWidth: true
                            text: (suggestionRow.modelData.path || "").replace(/\/$/, "")
                            color: FaifoTheme.t.accentHover
                            font.family: agentHost.monoFontFamily
                            font.pixelSize: FaifoTheme.markdownRecipe(FaifoTheme.dark, FaifoTheme.zoom).bodyPixels
                            // Long paths keep both the top folder and the file name.
                            elide: Text.ElideMiddle
                        }
                        Text {
                            text: suggestionRow.modelData.directory ? "Folder" : "File"
                            color: FaifoTheme.t.textMuted
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: FaifoTheme.dayDividerRecipe(FaifoTheme.dark, FaifoTheme.zoom).fontPixels
                        }
                    }
                    RowLayout {
                        anchors.fill: parent
                        visible: !suggestionRow.fileEntry
                        spacing: FaifoTheme.px(10, FaifoTheme.zoom)
                        Text {
                            text: suggestionRow.modelData.mention || ""
                            color: FaifoTheme.t.accentHover
                            font.family: agentHost.monoFontFamily
                            font.pixelSize: FaifoTheme.markdownRecipe(FaifoTheme.dark, FaifoTheme.zoom).bodyPixels
                            Layout.preferredWidth: FaifoTheme.px(150, FaifoTheme.zoom)
                            elide: Text.ElideRight
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Text {
                                Layout.fillWidth: true
                                text: suggestionRow.modelData.description || ""
                                color: FaifoTheme.t.textMain
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                                elide: Text.ElideRight
                            }
                            Text {
                                text: suggestionRow.modelData.kind === "conversation" ? (suggestionRow.modelData.detail || "") : (suggestionRow.modelData.source || "") + " skill"
                                color: FaifoTheme.t.textMuted
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: FaifoTheme.dayDividerRecipe(FaifoTheme.dark, FaifoTheme.zoom).fontPixels
                            }
                        }
                    }
                }
                background: Rectangle {
                    radius: FaifoTheme.px(8, FaifoTheme.zoom)
                    color: parent.highlighted || parent.hovered ? FaifoTheme.t.interactiveActive : "transparent"
                }
                onClicked: root.applySkillSuggestion(modelData)
            }
        }
    }

    RowLayout {
        id: composerFooter
        objectName: "composerFooter"
        anchors.left: composer.left
        anchors.right: composer.right
        anchors.top: composer.bottom
        // Measured from the composer's box, which the ring widens beyond the card.
        anchors.topMargin: FaifoTheme.px(4, FaifoTheme.zoom) + composer.recipe.ringWidth
        anchors.leftMargin: FaifoTheme.px(2, FaifoTheme.zoom) - composer.recipe.ringWidth
        anchors.rightMargin: FaifoTheme.px(2, FaifoTheme.zoom) - composer.recipe.ringWidth
        height: FaifoTheme.px(28, FaifoTheme.zoom)
        spacing: FaifoTheme.px(2, FaifoTheme.zoom)

        Kit.FaifoIconButton {
            id: attachButton
            objectName: "attachButton"
            Layout.minimumWidth: implicitWidth
            controlSize: Kit.FaifoTheme.ControlSize.Small
            glyphSize: composer.recipe.attachIconSize
            iconName: Kit.FaifoTheme.iconForLucide("plus")
            iconWeight: Kit.FaifoTheme.IconWeight.Regular
            text: "Attach files"
            showToolTip: false
            contentItem: Item {
                Kit.FaifoIcon {
                    objectName: "attachGlyph"
                    anchors.centerIn: parent
                    name: attachButton.iconName
                    box: attachButton.glyphSize
                    weight: attachButton.iconWeight
                    color: attachButton.recipe.text
                }
            }
            onClicked: agentHost.chooseAttachments()
            FaifoToolTip {
                objectName: "ketToolTip"
                visible: attachButton.hovered
                text: "Add images or text files"
            }
        }
        // Icon only, between the attachments and the permission: a first message to send later,
        // or this conversation's schedules. Its colour, tooltip and name say what is set.
        Kit.FaifoIconButton {
            id: scheduleClock
            objectName: "composerScheduleClock"
            readonly property var bridge: agentHost.scheduleBridge
            readonly property bool active: !!bridge && bridge.clockActive
            visible: !!bridge && bridge.clockVisible
            controlSize: Kit.FaifoTheme.ControlSize.Small
            Layout.minimumWidth: implicitWidth
            previewState: schedulePopover.visible || existingScheduleMenu.visible ? {hovered: true, focused: visualFocus} : null
            text: bridge && bridge.tooltip ? bridge.tooltip : "Schedule first message"
            showToolTip: false
            contentItem: Item {
                Kit.FaifoIcon {
                    objectName: "composerScheduleGlyph"
                    anchors.centerIn: parent
                    name: Kit.FaifoTheme.iconForLucide("clock")
                    box: FaifoTheme.px(14, FaifoTheme.zoom)
                    color: scheduleClock.active ? FaifoTheme.t.accentHover : FaifoTheme.t.textSecondary
                }
            }
            onClicked: {
                skillsPopup.close()
                permissionMenu.close()
                modelPopup.close()
                if (usageLimitsPopover.close)
                    usageLimitsPopover.close()
                if (!bridge)
                    return
                if (bridge.newConversation)
                    schedulePopover.open()
                else
                    existingScheduleMenu.open()
            }
            FaifoToolTip {
                objectName: "ketToolTip"
                visible: scheduleClock.hovered && !schedulePopover.visible && !existingScheduleMenu.visible
                text: scheduleClock.text
            }
        }
        Kit.FaifoButton {
            id: permissionButton
            Layout.minimumWidth: implicitWidth
            variant: Kit.FaifoTheme.ButtonVariant.Ghost
            controlSize: Kit.FaifoTheme.ControlSize.Small
            objectName: "permissionButton"
            // The mock's footer buttons: 7 px beside the label.
            leftPadding: FaifoTheme.px(7, FaifoTheme.zoom)
            rightPadding: FaifoTheme.px(7, FaifoTheme.zoom)
            // Keeps the hover fill while its menu is open, as the mock's footer buttons do.
            previewState: permissionMenu.visible ? {hovered: true, focused: visualFocus} : null
            Layout.minimumHeight: FaifoTheme.px(28, FaifoTheme.zoom)
            text: root.currentPermission.label
            contentItem: Row {
                spacing: FaifoTheme.px(6, FaifoTheme.zoom)
                FaifoIcon {
                    width: FaifoTheme.px(14, FaifoTheme.zoom)
                    height: FaifoTheme.px(14, FaifoTheme.zoom)
                    anchors.verticalCenter: parent.verticalCenter
                    name: FaifoTheme.iconForLucide((root.permissionIconSource(root.permission)).toString().split("/").pop().replace(/\.svg$/, ""))
                    color: root.permissionAccent
                    box: FaifoTheme.px(14, FaifoTheme.zoom)
                }
                Text {
                    text: permissionButton.text
                    visible: !composer.compactControls
                    color: root.permissionAccent
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: permissionButton.recipe.fontPixels
                    anchors.verticalCenter: parent.verticalCenter
                }
                FaifoIcon {
                    width: FaifoTheme.px(14, FaifoTheme.zoom)
                    height: FaifoTheme.px(14, FaifoTheme.zoom)
                    anchors.verticalCenter: parent.verticalCenter
                    visible: !composer.tightControls
                    name: FaifoTheme.iconForLucide("chevron-down")
                    rotation: permissionMenu.visible ? 180 : 0
                    color: root.permissionElevated ? root.permissionAccent : FaifoTheme.t.textMuted
                    box: FaifoTheme.px(14, FaifoTheme.zoom)
                }
            }
            onClicked: {
                skillsPopup.close();
                modelPopup.close();
                permissionMenu.open();
            }
            AgentPermissionMenu {
                id: permissionMenu
                workspace: area.workspace
                anchorItem: permissionButton
            }
            FaifoToolTip {
                objectName: "ketToolTip"
                visible: permissionButton.hovered
                text: "Permissions for the next message. Restricted actions are blocked without approval prompts."
            }
        }
        ComposerBranchButton {
            id: branchButton
            iconOnly: composer.compactControls
            arrow: !composer.tightControls
            Layout.minimumWidth: implicitWidth
            Layout.maximumWidth: implicitWidth
            Layout.minimumHeight: FaifoTheme.px(28, FaifoTheme.zoom)
            onPressed: {
                skillsPopup.close();
                permissionMenu.close();
                modelPopup.close();
            }
        }
        Kit.FaifoButton {
            id: skillsButton
            variant: Kit.FaifoTheme.ButtonVariant.Ghost
            controlSize: Kit.FaifoTheme.ControlSize.Small
            objectName: "skillsButton"
            Layout.minimumHeight: FaifoTheme.px(28, FaifoTheme.zoom)
            visible: false
            enabled: !agentHost.sessionRunning
            text: root.enabledSkillCount() > 0 ? "Skills " + root.enabledSkillCount() : "Skills"
            contentItem: Row {
                spacing: FaifoTheme.px(6, FaifoTheme.zoom)
                FaifoIcon {
                    width: FaifoTheme.px(14, FaifoTheme.zoom)
                    height: FaifoTheme.px(14, FaifoTheme.zoom)
                    anchors.verticalCenter: parent.verticalCenter
                    name: FaifoTheme.iconForLucide("zap")
                    color: root.enabledSkillCount() > 0 ? FaifoTheme.t.accentHover : FaifoTheme.t.textSecondary
                    box: FaifoTheme.px(14, FaifoTheme.zoom)
                }
                Text {
                    text: skillsButton.text
                    visible: !composer.compactControls
                    color: root.enabledSkillCount() > 0 ? FaifoTheme.t.accentHover : FaifoTheme.t.textSecondary
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: permissionButton.recipe.fontPixels
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            onClicked: {
                permissionMenu.close();
                modelPopup.close();
                agentHost.refreshSkills();
                skillsPopup.open();
            }
            AgentSkillsMenu {
                id: skillsPopup
                workspace: area.workspace
                anchorItem: skillsButton
            }
            FaifoToolTip {
                objectName: "ketToolTip"
                visible: skillsButton.hovered
                text: "Manage skills included with the next agent turn"
            }
        }
        Item {
            Layout.fillWidth: true
        }
        Kit.FaifoButton {
            id: modelButton
            variant: Kit.FaifoTheme.ButtonVariant.Ghost
            controlSize: Kit.FaifoTheme.ControlSize.Small
            objectName: "modelButton"
            leftPadding: FaifoTheme.px(7, FaifoTheme.zoom)
            rightPadding: FaifoTheme.px(7, FaifoTheme.zoom)
            // The model's name is the one thing in the row that shortens. A layout resizes only
            // items that fill, so it fills up to its own width.
            Layout.fillWidth: true
            Layout.maximumWidth: implicitWidth
            Layout.minimumWidth: FaifoTheme.px(root.providerSetup ? 60 : 40, FaifoTheme.zoom)
            Layout.minimumHeight: FaifoTheme.px(28, FaifoTheme.zoom)
            clip: true
            contentItem: RowLayout {
                spacing: FaifoTheme.px(6, FaifoTheme.zoom)
                // The provider cannot work: the button opens its setup guide again.
                FaifoIcon {
                    objectName: "modelButtonSetupWarning"
                    visible: !!root.providerSetup
                    Layout.preferredWidth: FaifoTheme.px(14, FaifoTheme.zoom)
                    Layout.preferredHeight: FaifoTheme.px(14, FaifoTheme.zoom)
                    name: "warning"
                    color: FaifoTheme.t.warning
                    box: FaifoTheme.px(14, FaifoTheme.zoom)
                }
                Text {
                    Layout.fillWidth: true
                    text: root.composerModelText()
                    color: root.providerSetup ? FaifoTheme.t.warning : FaifoTheme.t.textSecondary
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: modelButton.recipe.fontPixels
                    elide: Text.ElideRight
                    verticalAlignment: Text.AlignVCenter
                }
                FaifoIcon {
                    Layout.preferredWidth: FaifoTheme.px(14, FaifoTheme.zoom)
                    Layout.preferredHeight: FaifoTheme.px(14, FaifoTheme.zoom)
                    name: FaifoTheme.iconForLucide("chevron-down")
                    rotation: modelPopup.visible ? 180 : 0
                    color: FaifoTheme.t.textMuted
                    box: FaifoTheme.px(14, FaifoTheme.zoom)
                }
            }
            onClicked: {
                root.showProviderSetup();
                if (modelPopup.visible)
                    modelPopup.close();
                else
                    root.openModelPicker();
            }
            Accessible.name: "Choose model and reasoning effort"
            Accessible.description: root.providerSetup ? root.providerSetup.title : ""
            FaifoToolTip {
                objectName: "ketToolTip"
                visible: modelButton.hovered && !modelPopup.visible
                text: root.composerModelTooltip()
            }
        }
        UsageRingButton {
            id: usageRingButton

            Layout.alignment: Qt.AlignVCenter
            Layout.preferredWidth: implicitWidth
            Layout.preferredHeight: implicitHeight
            progress: root.usageRingProgress
            trackColor: FaifoTheme.t.borderStrong
            fillColor: root.usageRingProgress >= 0.9 ? FaifoTheme.t.warning : FaifoTheme.t.textSecondary
            hoverColor: FaifoTheme.t.surfaceHover
            onClicked: {
                skillsPopup.close();
                permissionMenu.close();
                modelPopup.close();
                usageLimitsPopover.toggleFromAnchor();
            }
            FaifoToolTip {
                objectName: "ketToolTip"
                visible: usageRingButton.hovered && !usageLimitsPopover.visible
                text: {
                    const pct = Math.round(root.usageRingProgress * 100);
                    if (root.usageContextScale > 0)
                        return "Context " + Math.round(root.usageContextPercent) + "% · usage limits";
                    if (root.usageContext.available)
                        return "Context " + pct + "% · usage limits";
                    if (root.weeklyQuota.available)
                        return "Weekly " + pct + "% · usage limits";
                    return "Context and usage limits";
                }
            }
        }
    }
    function placeAboveClock(popup) {
        const overlay = popup.parent
        if (!overlay)
            return
        const origin = scheduleClock.mapToItem(overlay, 0, 0)
        const width = popup.width > 0 ? popup.width : popup.implicitWidth
        const height = popup.height > 0 ? popup.height : popup.implicitHeight
        popup.x = Math.max(8, Math.min(origin.x, overlay.width - width - 8))
        const above = origin.y - height - 8
        popup.y = above >= 8 ? above : origin.y + scheduleClock.height + 8
    }
    ComposerSchedulePopover {
        id: schedulePopover
        objectName: "scheduleFirstMessagePopover"
        bridge: scheduleClock.bridge
        parent: Basic.Overlay.overlay
        onAboutToShow: area.placeAboveClock(schedulePopover)
        onOpened: area.placeAboveClock(schedulePopover)
        onWidthChanged: if (visible) area.placeAboveClock(schedulePopover)
        onHeightChanged: if (visible) area.placeAboveClock(schedulePopover)
    }
    FaifoMenu {
        id: existingScheduleMenu
        objectName: "existingScheduleMenu"
        parent: Basic.Overlay.overlay
        modal: true
        onAboutToShow: area.placeAboveClock(existingScheduleMenu)
        onOpened: area.placeAboveClock(existingScheduleMenu)
        onWidthChanged: if (visible) area.placeAboveClock(existingScheduleMenu)
        onHeightChanged: if (visible) area.placeAboveClock(existingScheduleMenu)
        FaifoMenuSection { text: scheduleClock.bridge ? scheduleClock.bridge.existingName : "Schedule" }
        FaifoMenuItem {
            text: "Edit"
            iconName: "edit"
            onTriggered: {
                if (scheduleClock.bridge)
                    scheduleClock.bridge.edit()
                existingScheduleMenu.close()
            }
        }
        FaifoMenuItem {
            text: scheduleClock.bridge && scheduleClock.bridge.clockActive ? "Pause" : "Resume"
            onTriggered: {
                if (scheduleClock.bridge)
                    scheduleClock.bridge.pause()
                existingScheduleMenu.close()
            }
        }
        FaifoMenuItem {
            text: "Open in Schedules"
            onTriggered: {
                if (scheduleClock.bridge)
                    scheduleClock.bridge.openSchedules()
                existingScheduleMenu.close()
            }
        }
    }
}
