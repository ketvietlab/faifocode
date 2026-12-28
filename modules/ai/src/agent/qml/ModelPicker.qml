import Faifo
import QtQuick
import Faifo as Kit
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts

Basic.Popup {
    id: picker
    objectName: "modelPopup"
    readonly property var look: Kit.FaifoTheme.dialogRecipe(Kit.FaifoTheme.dark, Kit.FaifoTheme.zoom)

    required property Item viewport
    required property Item anchorItem
    property var models: []
    property var efforts: []
    property string selectedModel: ""
    property string selectedEffort: ""
    property string defaultEffort: ""
    property string selectedProvider: "codex"
    property bool loading: false
    property bool available: false
    property double configurationRevision: 0
    property double draftRevision: 0
    property var compactWindow: null
    property bool compactSupported: false
    property int modelCapacity: 0
    property bool applying: false
    property string applyError: ""
    property string blockedReason: ""
    property string draftModel: ""
    property string draftEffort: ""
    // T-59: whether the user picked a provider, model or effort since the picker opened.
    property bool agentPicked: false
    readonly property bool canCustomizeCompact: compactSupported && ["codex", "claude"].indexOf(selectedProviderTab) >= 0
    readonly property int selectedCapacity: {
        for (let model of providerModels) {
            if (catalogMatches(model, draftModel) && Number(model.modelContextWindow) > 0) return Number(model.modelContextWindow)
        }
        return draftModel === selectedModel && selectedProviderTab === selectedProvider ? modelCapacity : 0
    }
    property var effortLabel: function(value) { return value }
    // Row titles and supporting text follow the mock's Model & context dialog.
    readonly property real titlePixels: FaifoTheme.px(15, FaifoTheme.zoom)
    readonly property real bodyPixels: FaifoTheme.px(13, FaifoTheme.zoom)

    property string selectedProviderTab: "codex"
    // While a turn runs the conversation keeps its provider; the other tabs say when to switch.
    property string lockedProvider: ""

    readonly property bool hasClaudeModels: {
        for (let i = 0; i < models.length; ++i)
            if (models[i].provider === "claude" && !models[i].hidden) return true
        return false
    }
    readonly property bool hasCursorModels: {
        for (let i = 0; i < models.length; ++i)
            if (models[i].provider === "cursor" && !models[i].hidden) return true
        return false
    }
    readonly property string cursorInstallCommand: Qt.platform.os === "windows"
        ? "irm 'https://cursor.com/install?win32=true' | iex"
        : "curl https://cursor.com/install -fsS | bash"
    readonly property bool hasCopilotModels: models.some(function(model) {
        return model.provider === "copilot" && !model.hidden
            && model.permissions && model.permissions.length > 0
    })
    // The command comes from FaifoEngine, which knows the tested version; empty until it
    // reports a missing CLI.
    readonly property string copilotInstallCommand: {
        const setup = ((agentHost.providerRuntime || {}).setups || {}).copilot
        return setup && setup.id === "cli-missing" ? setup.steps[0].command || "" : ""
    }
    readonly property string copilotInstallHint: copilotInstallCommand
        ? "Install GitHub Copilot CLI: " + copilotInstallCommand
        : "Set up GitHub Copilot CLI in Settings → Providers."
    readonly property bool hasAntigravityModels: models.some(function(model) {
        return model.provider === "antigravity" && !model.hidden
            && model.permissions && model.permissions.length > 0
    })
    // As for Grok Build, the command comes from FaifoEngine.
    readonly property string antigravityInstallCommand: {
        const setup = ((agentHost.providerRuntime || {}).setups || {}).antigravity
        return setup && setup.id === "cli-missing" ? setup.steps[0].command || "" : ""
    }
    readonly property string antigravityInstallHint: antigravityInstallCommand
        ? "Install Google Antigravity CLI (latest release): " + antigravityInstallCommand
        : "Set up Google Antigravity in Settings → Providers."
    readonly property bool hasGrokModels: models.some(function(model) {
        return model.provider === "grok" && !model.hidden
            && model.permissions && model.permissions.length > 0
    })
    // An older FaifoEngine lists its agents without Grok Build: installing it would not help.
    readonly property bool engineLacksGrok: {
        const listed = (agentHost.providerRuntime || {}).providers || {}
        return Object.keys(listed).length > 0 && !("grok" in listed)
    }
    // As for Copilot, the command comes from FaifoEngine.
    readonly property string grokInstallCommand: {
        const setup = ((agentHost.providerRuntime || {}).setups || {}).grok
        return setup && setup.id === "cli-missing" ? setup.steps[0].command || "" : ""
    }
    readonly property string grokInstallHint: grokInstallCommand
        ? "Install Grok Build: " + grokInstallCommand
        : "Set up Grok Build in Settings → Providers."
    // Some agents' permission modes come from their daemon adapters only.
    readonly property var providerModels: models.filter(function(model) {
        return model.provider === picker.selectedProviderTab && !model.hidden
            && ((model.provider !== "copilot" && model.provider !== "antigravity"
                 && model.provider !== "grok")
                || (model.permissions && model.permissions.length > 0
                && !(picker.draftSetup && picker.draftSetup.blocking)))
    })
    readonly property var filteredModels: {
        const query = modelSearch.text.trim().toLocaleLowerCase()
        return providerModels.filter(function(model) {
            return ((model.displayName || "") + " " + model.model + " " + (model.description || ""))
                .toLocaleLowerCase().indexOf(query) !== -1
        })
    }
    function catalogMatches(entry, selected) {
        if (!entry || !selected)
            return false
        if (entry.model === selected || entry.id === selected)
            return true
        const variants = entry.efforts || []
        for (let i = 0; i < variants.length; ++i)
            if (variants[i].model === selected)
                return true
        return false
    }
    readonly property var displayedEfforts: {
        const models = providerModels
        for (let i = 0; i < models.length; ++i)
            if (catalogMatches(models[i], draftModel))
                return models[i].supportedReasoningEfforts || []
        if (models.length > 0)
            return models[0].supportedReasoningEfforts || []
        return []
    }
    readonly property int effortIndex: {
        for (let i = 0; i < displayedEfforts.length; ++i)
            if (displayedEfforts[i].reasoningEffort === draftEffort) return i
        return -1
    }

    signal modelSelected(var model)
    signal effortSelected(string effort)
    signal applyRequested(string model, string effort, string provider, var changes)
    signal refreshRequested()
    // Show setup steps on the provider's banner (ADR 0110).
    signal setupGuideRequested(string provider)
    // The browsed provider's setup guide, whether or not the conversation still shows it.
    readonly property var setups: (agentHost.providerRuntime || {}).setups || {}
    readonly property var draftSetup: setups[selectedProviderTab] || null
    function hasSetup(provider) { return !!setups[provider] }

    parent: Overlay.overlay
    function revealControl(item) {
        const flick = settingsScroll.contentItem
        if (!flick || flick.contentY === undefined) return
        const top = item.mapToItem(settingsBody, 0, 0).y
        const inset = FaifoTheme.px(8, FaifoTheme.zoom)
        let offset = flick.contentY
        if (top < offset + inset) offset = top - inset
        else if (top + item.height > offset + flick.height - inset)
            offset = top + item.height - flick.height + inset
        flick.contentY = Math.max(0, Math.min(offset, Math.max(0, flick.contentHeight - flick.height)))
    }
    width: Math.min(FaifoTheme.px(500, FaifoTheme.zoom), viewport.width - FaifoTheme.px(32, FaifoTheme.zoom))
    height: Math.min(settingsBody.implicitHeight + FaifoTheme.px(126, FaifoTheme.zoom) + 2, viewport.height - FaifoTheme.px(32, FaifoTheme.zoom))
    x: (viewport.width - width) / 2
    y: (viewport.height - height) / 2
    padding: 0
    focus: true
    modal: true
    dim: true
    closePolicy: applying ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onOpened: {
        modelSearch.clear()
        draftRevision = configurationRevision
        draftModel = selectedModel
        draftEffort = selectedEffort
        // A retired agent has no tab, so applying moves the conversation to the one shown.
        agentPicked = !!(agentHost.retiredProviders || {})[selectedProvider]
        compactControl.reset(compactWindow)
        let tab = selectedProvider || "codex"
        let matchedPreferred = false
        for (let i = 0; i < models.length; ++i) {
            if (models[i].provider === tab && catalogMatches(models[i], selectedModel)) {
                matchedPreferred = true
                break
            }
        }
        if (!matchedPreferred && selectedModel && tab !== "copilot") {
            for (let i = 0; i < models.length; ++i) {
                if (catalogMatches(models[i], selectedModel) && models[i].provider) {
                    tab = models[i].provider
                    break
                }
            }
        }
        // A provider with a setup guide keeps its tab, so its banner says what to do.
        if (tab === "claude" && !hasClaudeModels && !hasSetup("claude")) tab = "codex"
        if (tab === "cursor" && !hasCursorModels && !hasSetup("cursor")) tab = "codex"
        if (tab === "copilot" && !hasCopilotModels && !hasSetup("copilot")) tab = "codex"
        if (tab === "antigravity" && !hasAntigravityModels && !hasSetup("antigravity")) tab = "codex"
        if (tab === "grok" && !hasGrokModels && !hasSetup("grok")) tab = "codex"
        // A retired agent has no tab: its conversation moves to another agent from here.
        const retired = agentHost.retiredProviders || {}
        if (retired[tab]) tab = "codex"
        if (lockedProvider && !retired[lockedProvider]) tab = lockedProvider
        selectedProviderTab = tab
        syncCurrentModel()
        modelSearch.forceActiveFocus()
    }
    onApplyErrorChanged: { if (applyError && !applying) draftRevision = configurationRevision }
    onSelectedModelChanged: syncCurrentModel()
    onClosed: anchorItem.forceActiveFocus()

    Overlay.modal: Rectangle { color: picker.look.backdrop }
    background: Rectangle {
        radius: picker.look.radius
        color: picker.look.background
        border.width: 1
        border.color: picker.look.border
    }

    function chooseDraft(model) {
        if (applying || blockedReason) return
        agentPicked = true
        draftModel = model.model || model.id || ""
        draftEffort = model.defaultReasoningEffort || ""
        syncCurrentModel()
    }

    function chooseCurrentModel() {
        const model = filteredModels[modelList.currentIndex]
        if (available && !loading && model) chooseDraft(model)
    }

    function syncCurrentModel() {
        let selected = -1
        for (let i = 0; i < filteredModels.length; ++i)
            if (catalogMatches(filteredModels[i], draftModel)) selected = i
        modelList.currentIndex = selected >= 0 ? selected : filteredModels.length > 0 ? 0 : -1
    }

    function restoreDefaults() {
        let defaultModel = providerModels.length > 0 ? providerModels[0] : null
        for (let model of providerModels)
            if (model.isDefault) defaultModel = model
        if (defaultModel) chooseDraft(defaultModel)
        else if (defaultEffort) draftEffort = defaultEffort
        compactControl.reset(null)
        modelSearch.clear()
    }

    contentItem: ColumnLayout {
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: FaifoTheme.px(65, FaifoTheme.zoom)
            Layout.leftMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(14, FaifoTheme.zoom)
            spacing: FaifoTheme.px(8, FaifoTheme.zoom)

            Text {
                Layout.fillWidth: true
                text: qsTr("Model & context")
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: picker.look.titlePixels
                font.weight: picker.look.titleWeight
            }
            Basic.ToolButton {
                id: closeButton
                objectName: "closeModelPickerButton"
                Layout.preferredWidth: FaifoTheme.px(34, FaifoTheme.zoom)
                Layout.preferredHeight: FaifoTheme.px(34, FaifoTheme.zoom)
                padding: FaifoTheme.px(9, FaifoTheme.zoom)
                contentItem: Item {
                    implicitWidth: FaifoTheme.px(16, FaifoTheme.zoom)
                    implicitHeight: implicitWidth
                    FaifoIcon {
                        anchors.centerIn: parent
                        box: Math.min(parent.width, parent.height)
                        name: FaifoTheme.iconForLucide("plus")
                        rotation: 45
                        color: FaifoTheme.t.textMuted
                    }
                }
                background: Rectangle {
                    radius: FaifoTheme.px(6, FaifoTheme.zoom)
                    color: closeButton.hovered || closeButton.visualFocus
                           ? FaifoTheme.t.surfaceHover : "transparent"
                }
                enabled: !picker.applying
                onClicked: picker.close()
                Accessible.name: "Close model picker"
                FaifoToolTip {
                    objectName: "ketToolTip"
                    visible: closeButton.hovered
                    text: "Close"
                }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: FaifoTheme.t.panelBorder }

        Basic.ScrollView {
            id: settingsScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            ColumnLayout {
                id: settingsBody
                width: settingsScroll.availableWidth
                spacing: 0
        ModelProviderSelect {
            objectName: "providerSelectRow"
            Layout.fillWidth: true
            providers: agentHost.providerChoices || []
            Layout.leftMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.topMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            selectedProvider: picker.selectedProviderTab
            lockedProvider: picker.lockedProvider
            hasClaudeModels: picker.hasClaudeModels
            hasCursorModels: picker.hasCursorModels
            hasCopilotModels: picker.hasCopilotModels
            hasAntigravityModels: picker.hasAntigravityModels
            hasGrokModels: picker.hasGrokModels
            cursorInstallCommand: picker.cursorInstallCommand
            copilotInstallHint: picker.copilotInstallHint
            antigravityInstallHint: picker.antigravityInstallHint
            grokInstallHint: picker.grokInstallHint
            engineLacksGrok: picker.engineLacksGrok
            setupProviders: Object.keys(picker.setups)
            onProviderPicked: picker.agentPicked = true
            onProviderChosen: (provider) => {
                picker.selectedProviderTab = provider
                if (picker.providerModels.length > 0) picker.chooseDraft(picker.providerModels[0])
                picker.syncCurrentModel()
            }
        }

        // A provider with a setup guide: what is wrong and the way to the guide, as the mock's
        // Model & context.
        Kit.FaifoBanner {
            objectName: "modelPickerSetupBanner"
            visible: !!picker.draftSetup
            Layout.fillWidth: true
            Layout.leftMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.topMargin: FaifoTheme.px(10, FaifoTheme.zoom)
            Layout.bottomMargin: FaifoTheme.px(12, FaifoTheme.zoom)
            tone: picker.draftSetup && picker.draftSetup.tone === "danger" ? FaifoTheme.BannerTone.Danger : FaifoTheme.BannerTone.Warning
            title: picker.draftSetup ? picker.draftSetup.title : ""
            message: !picker.draftSetup ? ""
                   : picker.providerModels.length === 0 ? picker.draftSetup.name + "'s models appear once it is set up."
                   : picker.draftSetup.blocking ? "You can choose a model now. " + picker.draftSetup.name + " starts turns once it is set up."
                   : picker.draftSetup.summary || picker.draftSetup.reason || ""
            actionText: "Show setup steps"
            onActionTriggered: picker.setupGuideRequested(picker.selectedProviderTab)
        }

        Text {
            visible: !picker.draftSetup
            Layout.fillWidth: true
            Layout.leftMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.topMargin: FaifoTheme.px(10, FaifoTheme.zoom)
            Layout.bottomMargin: FaifoTheme.px(2, FaifoTheme.zoom)
            text: picker.selectedProviderTab === "claude"
                  ? "Claude uses the local Agent SDK sidecar."
                  : picker.selectedProviderTab === "cursor"
                    ? (picker.hasCursorModels
                       ? "Cursor lists models from the installed CLI (`agent models`)."
                       : "Install Cursor CLI: " + picker.cursorInstallCommand)
                  : picker.selectedProviderTab === "copilot"
                    ? (picker.hasCopilotModels
                       ? "GitHub Copilot lists models from its installed CLI through ACP."
                       : picker.copilotInstallHint)
                  : picker.selectedProviderTab === "antigravity"
                    ? (picker.hasAntigravityModels
                       ? "Google Antigravity lists models from its installed CLI (`agy models`)."
                       : picker.antigravityInstallHint)
                  : picker.selectedProviderTab === "grok"
                    ? (picker.hasGrokModels
                       ? "Grok Build lists the models of your account. It cannot review without Full access."
                       : picker.engineLacksGrok ? "Update FaifoEngine to use Grok Build."
                       : picker.grokInstallHint)
                  : picker.hasCopilotModels
                    ? "Codex is ready. GitHub Copilot is available."
                  : picker.hasClaudeModels && picker.hasCursorModels
                    ? "Codex is ready. Claude and Cursor are available."
                  : picker.hasClaudeModels
                    ? "Codex is ready. Claude is available."
                  : picker.hasCursorModels
                    ? "Codex is ready. Cursor is available."
                    : "Codex is ready. Other providers are not supported yet."
            color: FaifoTheme.t.textMuted
            font.family: FaifoTheme.fontFamily
            font.pixelSize: picker.bodyPixels
            elide: Text.ElideRight
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: picker.look.paddingInline
            Layout.rightMargin: picker.look.paddingInline
            Layout.topMargin: FaifoTheme.px(10, FaifoTheme.zoom)
            Layout.bottomMargin: FaifoTheme.px(6, FaifoTheme.zoom)
            Kit.FaifoTextField {
                id: modelSearch
                objectName: "modelSearch"
                Layout.fillWidth: true
                leadingIcon: Kit.FaifoTheme.iconForLucide("search")
                placeholderText: "Search models…"
                Accessible.name: "Search models"
                Keys.onDownPressed: {
                    if (modelList.count > 0) {
                        modelList.currentIndex = Math.max(0, modelList.currentIndex)
                        modelList.forceActiveFocus()
                    }
                }
                onAccepted: picker.chooseCurrentModel()
            }
            Kit.FaifoIconButton {
                objectName: "clearModelSearchButton"
                iconName: Kit.FaifoTheme.iconForLucide("x")
                text: "Clear model search"
                visible: modelSearch.text.length > 0
                onClicked: { modelSearch.clear(); modelSearch.forceActiveFocus() }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: FaifoTheme.px(Math.max(60, Math.min(180, picker.filteredModels.length * 60)), FaifoTheme.zoom)
            Layout.minimumHeight: FaifoTheme.px(48, FaifoTheme.zoom)
            Layout.leftMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(22, FaifoTheme.zoom)

            ListView {
                id: modelList
                objectName: "modelPickerList"
                anchors.fill: parent
                clip: true
                spacing: 0
                visible: !picker.loading && picker.available
                model: picker.filteredModels
                currentIndex: -1
                keyNavigationEnabled: true
                keyNavigationWraps: true
                onModelChanged: picker.syncCurrentModel()
                Keys.onReturnPressed: picker.chooseCurrentModel()
                Keys.onEnterPressed: picker.chooseCurrentModel()
                Keys.onSpacePressed: picker.chooseCurrentModel()

                delegate: Basic.ItemDelegate {
                    id: modelRow
                    required property var modelData
                    required property int index
                    objectName: "modelOption_" + modelData.model
                    width: ListView.view.width
                    height: FaifoTheme.px(60, FaifoTheme.zoom)
                    padding: 0
                    highlighted: picker.catalogMatches(modelData, picker.draftModel)
                    Accessible.name: modelData.displayName || modelData.model

                    contentItem: RowLayout {
                        spacing: FaifoTheme.px(10, FaifoTheme.zoom)
                        FaifoRadio {
                            Layout.leftMargin: FaifoTheme.px(2, FaifoTheme.zoom)
                            // The row owns the choice; a click must not break this binding.
                            checkable: false
                            checked: modelRow.highlighted
                            focusPolicy: Qt.NoFocus
                            onClicked: modelRow.clicked()
                            Accessible.ignored: true
                        }
                        Column {
                            Layout.fillWidth: true
                            spacing: FaifoTheme.px(3, FaifoTheme.zoom)
                            Text {
                                width: parent.width
                                text: modelRow.modelData.displayName || modelRow.modelData.model
                                elide: Text.ElideRight
                                color: FaifoTheme.t.textMain
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: picker.titlePixels
                                font.weight: Font.DemiBold
                            }
                            Text {
                                width: parent.width
                                text: modelRow.modelData.description || modelRow.modelData.model
                                elide: Text.ElideRight
                                color: FaifoTheme.t.textMuted
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: picker.bodyPixels
                            }
                        }
                        Rectangle {
                            visible: modelRow.index === 0
                            Layout.preferredWidth: FaifoTheme.px(50, FaifoTheme.zoom)
                            Layout.preferredHeight: FaifoTheme.px(22, FaifoTheme.zoom)
                            radius: FaifoTheme.px(4, FaifoTheme.zoom)
                            color: FaifoTheme.t.interactiveBg
                            border.color: FaifoTheme.t.panelBorder
                            Text {
                                anchors.centerIn: parent
                                text: "Default"
                                color: FaifoTheme.t.textSecondary
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: FaifoTheme.dayDividerRecipe(FaifoTheme.dark, FaifoTheme.zoom).fontPixels
                            }
                        }
                    }
                    background: Item {
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 1
                            visible: modelRow.index < modelList.count - 1
                            color: FaifoTheme.t.panelBorder
                        }
                        Rectangle {
                            anchors.fill: parent
                            radius: FaifoTheme.px(5, FaifoTheme.zoom)
                            color: modelRow.hovered ? FaifoTheme.t.surfaceHover : "transparent"
                            border.color: modelRow.visualFocus || (modelList.activeFocus && modelRow.ListView.isCurrentItem)
                                          ? FaifoTheme.t.colorFocus : "transparent"
                        }
                    }
                    onClicked: {
                        modelList.currentIndex = index
                        picker.chooseDraft(modelData)
                    }
                    FaifoToolTip {
                        objectName: "ketToolTip"
                        visible: modelRow.hovered
                        text: modelData.description || modelData.model
                    }
                }
                ScrollBar.vertical: Basic.ScrollBar { policy: ScrollBar.AsNeeded }
            }

            ColumnLayout {
                anchors.centerIn: parent
                width: parent.width
                spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                visible: picker.loading || !picker.available || picker.filteredModels.length === 0
                Text {
                    objectName: "modelPickerEmptyState"
                    Layout.fillWidth: true
                    text: picker.draftSetup && picker.providerModels.length === 0 ? "Models appear once " + picker.draftSetup.name + " is set up"
                          : !picker.available ? "Codex CLI unavailable" : picker.loading ? "Loading models..."
                          : picker.providerModels.length === 0 ? "Models unavailable" : "No models found"
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    color: FaifoTheme.t.textMuted
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                }
                Basic.Button {
                    id: retryModels
                    objectName: "retryModelsButton"
                    Layout.alignment: Qt.AlignHCenter
                    visible: picker.available && !picker.loading
                    text: picker.providerModels.length === 0 ? "Retry" : "Clear search"
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                    implicitHeight: FaifoTheme.px(32, FaifoTheme.zoom)
                    horizontalPadding: FaifoTheme.px(12, FaifoTheme.zoom)
                    contentItem: Text {
                        text: retryModels.text
                        font: retryModels.font
                        color: FaifoTheme.t.textMain
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: FaifoTheme.px(5, FaifoTheme.zoom)
                        color: retryModels.hovered ? FaifoTheme.t.surfaceHover : FaifoTheme.t.interactiveBg
                        border.color: retryModels.visualFocus ? FaifoTheme.t.colorFocus : FaifoTheme.t.borderStrong
                    }
                    onClicked: {
                        modelSearch.clear()
                        if (picker.providerModels.length === 0) picker.refreshRequested()
                        else modelSearch.forceActiveFocus()
                    }
                }
            }
        }

        Rectangle {
            visible: picker.displayedEfforts.length > 1
            Layout.fillWidth: true
            Layout.leftMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.topMargin: FaifoTheme.px(6, FaifoTheme.zoom)
            Layout.preferredHeight: 1
            color: FaifoTheme.t.panelBorder
        }

        ColumnLayout {
            visible: picker.displayedEfforts.length > 1
            Layout.fillWidth: true
            Layout.leftMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.topMargin: FaifoTheme.px(16, FaifoTheme.zoom)
            Layout.bottomMargin: FaifoTheme.px(12, FaifoTheme.zoom)
            spacing: FaifoTheme.px(6, FaifoTheme.zoom)

            RowLayout {
                Layout.fillWidth: true
                Text {
                    Layout.fillWidth: true
                    text: "Reasoning effort"
                    color: effortSlider.recipe.label
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: effortSlider.recipe.labelPixels
                    font.weight: effortSlider.recipe.labelWeight
                }
                Text {
                    objectName: "selectedEffortLabel"
                    text: picker.draftEffort ? picker.effortLabel(picker.draftEffort) : "Default"
                    color: effortSlider.recipe.value
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: effortSlider.recipe.labelPixels
                }
            }

            Basic.Slider {
                id: effortSlider
                objectName: "effortSlider"
                Layout.fillWidth: true
                Layout.preferredHeight: recipe.notchHeight
                from: 0
                to: Math.max(1, picker.displayedEfforts.length - 1)
                stepSize: 1
                snapMode: Slider.SnapAlways
                value: Math.max(0, picker.effortIndex)
                enabled: picker.available && !picker.loading && !picker.applying && !picker.blockedReason && picker.displayedEfforts.length > 1
                onPressedChanged: if (pressed) picker.agentPicked = true
                onMoved: {
                    picker.agentPicked = true
                    const index = Math.round(value)
                    if (index >= 0 && index < picker.displayedEfforts.length)
                        picker.draftEffort = picker.displayedEfforts[index].reasoningEffort
                }
                // The kit's notched step slider (FaifoStepSlider), drawn from faifo::sliderRecipe and
                // faifo::stepNotchCentre: a pill holds the track with one dot per effort, the chosen
                // effort is a ringed thumb and the track fills up to it. It stays a Slider because
                // no effort may be chosen yet (the thumb and fill hide) and only a user move picks
                // one. The padding puts the handle's centre on the notches, so a press or drag
                // snaps to the nearest one.
                readonly property var recipe: FaifoTheme.sliderRecipe(FaifoTheme.dark, FaifoTheme.zoom, hovered, pressed, enabled, visualFocus)
                readonly property int steps: Math.max(2, picker.displayedEfforts.length)
                readonly property real trackStart: recipe.notchInset - recipe.notchTrackHeight / 2
                function centre(index) {
                    return FaifoTheme.stepNotchCentre(width, recipe.notchInset, steps, index)
                }
                hoverEnabled: true
                topPadding: 0
                bottomPadding: 0
                leftPadding: recipe.notchInset - recipe.notchThumbSize / 2
                rightPadding: leftPadding
                opacity: recipe.opacity
                background: Rectangle {
                    objectName: "effortTrack"
                    width: effortSlider.width
                    height: effortSlider.height
                    radius: height / 2
                    color: effortSlider.recipe.notchPill
                    Rectangle {
                        x: effortSlider.trackStart
                        y: (parent.height - height) / 2
                        width: Math.max(0, parent.width - effortSlider.trackStart * 2)
                        height: effortSlider.recipe.notchTrackHeight
                        radius: height / 2
                        color: effortSlider.recipe.track
                    }
                    Rectangle {
                        objectName: "effortFill"
                        x: effortSlider.trackStart
                        y: (parent.height - height) / 2
                        width: Math.max(0, effortSlider.handle.x + effortSlider.handle.width / 2
                                        - effortSlider.trackStart + effortSlider.recipe.notchTrackHeight / 2)
                        height: effortSlider.recipe.notchTrackHeight
                        radius: height / 2
                        color: effortSlider.recipe.fill
                        visible: picker.effortIndex >= 0
                    }
                    Repeater {
                        model: picker.displayedEfforts.length
                        Rectangle {
                            required property int index
                            objectName: "effortNotch" + index
                            width: effortSlider.recipe.notchDotSize
                            height: width
                            radius: width / 2
                            x: effortSlider.centre(index) - width / 2
                            y: (parent.height - height) / 2
                            color: effortSlider.recipe.notch
                        }
                    }
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: effortSlider.recipe.focusRingWidth / 2
                        visible: effortSlider.recipe.focusRing.a > 0
                        radius: height / 2
                        color: "transparent"
                        border.width: effortSlider.recipe.focusRingWidth
                        border.color: effortSlider.recipe.focusRing
                    }
                }
                handle: Rectangle {
                    objectName: "effortHandle"
                    x: effortSlider.leftPadding + effortSlider.visualPosition * (effortSlider.availableWidth - width)
                    y: (effortSlider.height - height) / 2
                    width: effortSlider.recipe.notchThumbSize
                    height: width
                    radius: width / 2
                    visible: picker.effortIndex >= 0
                    color: effortSlider.recipe.handle
                    border.width: effortSlider.recipe.notchRingWidth
                    border.color: effortSlider.recipe.handleBorder
                    Rectangle {
                        anchors.centerIn: parent
                        width: effortSlider.recipe.notchDotSize
                        height: width
                        radius: width / 2
                        color: effortSlider.recipe.fill
                    }
                }
                Accessible.name: "Reasoning effort"
                Accessible.description: picker.effortLabel(picker.draftEffort)
            }

            // Only the range ends are named, as FaifoStepSlider does; the header shows the current step.
            Item {
                readonly property var recipe: FaifoTheme.sliderRecipe(FaifoTheme.dark, FaifoTheme.zoom, false, false, true, false)
                Layout.fillWidth: true
                Layout.preferredHeight: effortMinLabel.implicitHeight
                Text {
                    id: effortMinLabel
                    objectName: "effortMinLabel"
                    text: picker.displayedEfforts.length > 1 ? picker.effortLabel(picker.displayedEfforts[0].reasoningEffort) : ""
                    color: parent.recipe.rangeLabel
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: parent.recipe.rangePixels
                }
                Text {
                    objectName: "effortMaxLabel"
                    anchors.right: parent.right
                    text: picker.displayedEfforts.length > 1 ? picker.effortLabel(picker.displayedEfforts[picker.displayedEfforts.length - 1].reasoningEffort) : ""
                    color: parent.recipe.rangeLabel
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: parent.recipe.rangePixels
                }
            }
        }

        CompactWindowControl {
            id: compactControl
            Layout.fillWidth: true
            Layout.leftMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.topMargin: FaifoTheme.px(16, FaifoTheme.zoom)
            Layout.bottomMargin: FaifoTheme.px(21, FaifoTheme.zoom)

            onFocusRequested: (item) => picker.revealControl(item)
            supported: picker.canCustomizeCompact
            capacity: picker.selectedCapacity
            blocked: picker.applying || picker.blockedReason.length > 0
            blockedReason: picker.blockedReason
        }
        Text {
            objectName: "modelConfigurationError"
            Layout.fillWidth: true
            Layout.leftMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.bottomMargin: FaifoTheme.px(12, FaifoTheme.zoom)
            visible: picker.applyError.length > 0
            text: picker.applyError
            wrapMode: Text.Wrap
            color: FaifoTheme.t.danger
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
            Accessible.role: Accessible.AlertMessage
        }
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: FaifoTheme.t.panelBorder }

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: FaifoTheme.px(61, FaifoTheme.zoom)
            Layout.leftMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            Layout.rightMargin: FaifoTheme.px(22, FaifoTheme.zoom)
            spacing: FaifoTheme.px(8, FaifoTheme.zoom)
            Item { Layout.fillWidth: true }
            Basic.Button {
                id: resetEffort
                objectName: "resetEffortButton"
                text: "Restore defaults"
                enabled: picker.available && !picker.loading &&
                         (compactControl.requested !== null || (picker.defaultEffort.length > 0 && picker.defaultEffort !== picker.draftEffort) ||
                          (picker.providerModels.length > 0 && picker.providerModels[0].model !== picker.draftModel))
                implicitHeight: FaifoTheme.px(34, FaifoTheme.zoom)
                horizontalPadding: FaifoTheme.px(12, FaifoTheme.zoom)
                contentItem: Text {
                    text: resetEffort.text
                    color: resetEffort.enabled ? FaifoTheme.t.textMain : FaifoTheme.t.textDisabled
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: FaifoTheme.px(5, FaifoTheme.zoom)
                    color: resetEffort.hovered ? FaifoTheme.t.surfaceHover : "transparent"
                }
                onClicked: picker.restoreDefaults()
            }
            Basic.Button {
                id: cancelButton
                objectName: "cancelModelButton"
                text: qsTr("Cancel")
                enabled: !picker.applying
                implicitHeight: FaifoTheme.px(34, FaifoTheme.zoom)
                horizontalPadding: FaifoTheme.px(12, FaifoTheme.zoom)
                contentItem: Text {
                    text: cancelButton.text
                    color: FaifoTheme.t.textMain
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle { radius: FaifoTheme.px(5, FaifoTheme.zoom); color: cancelButton.hovered ? FaifoTheme.t.surfaceHover : "transparent" }
                onClicked: picker.close()
            }
            Basic.Button {
                id: applyButton
                objectName: "applyModelButton"
                text: picker.applying ? qsTr("Applying…") : picker.applyError ? qsTr("Retry") : qsTr("Apply")
                enabled: picker.available && !picker.loading && !picker.applying && !picker.blockedReason && compactControl.valid && picker.draftModel.length > 0
                         // A tab without models keeps the previous provider's model: nothing to apply.
                         && picker.providerModels.length > 0
                implicitHeight: FaifoTheme.px(34, FaifoTheme.zoom)
                horizontalPadding: FaifoTheme.px(15, FaifoTheme.zoom)
                contentItem: Text {
                    text: applyButton.text
                    color: FaifoTheme.t.actionPrimaryInk
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: FaifoTheme.px(5, FaifoTheme.zoom)
                    color: applyButton.pressed ? FaifoTheme.t.actionPrimaryActive
                           : applyButton.hovered ? FaifoTheme.t.actionPrimaryHover : FaifoTheme.t.actionPrimaryBg
                }
                onClicked: picker.applyRequested(picker.draftModel, picker.draftEffort, picker.selectedProviderTab,
                    picker.compactSupported ? {agent_picked: picker.agentPicked, compactWindow: compactControl.requested, expected_revision: picker.draftRevision} : {agent_picked: picker.agentPicked, expected_revision: picker.draftRevision})
            }
        }
    }
}
