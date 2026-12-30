import Faifo
import QtQuick
import Faifo as Kit
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Effects
import QtQuick.Layouts
import "TranscriptPosition.js" as TranscriptPosition

Item {
    id: root
    objectName: "agentWorkspaceRoot"

    property alias prompt: composerArea.prompt
    property alias permissionMenu: composerArea.permissionMenu
    property alias skillsPopup: composerArea.skillsPopup
    property alias modelButton: composerArea.modelButton
    property alias usageRingButton: composerArea.usageRingButton
    property alias modelPicker: modelPopup
    property alias imageViewer: imagePreview
    property alias terminalPreview: terminalAttachmentPreview
    property alias limitsPopover: usageLimitsPopover
    function scheduleDraftSave() { composerDraftSaveTimer.restart() }

    // The reading column the transcript text and composer share, as in the mock: the host
    // sets its width (760 by default); 0 lets the conversation fill the pane.
    readonly property real conversationColumnWidth: agentHost.conversationWidth > 0
        ? FaifoTheme.px(agentHost.conversationWidth, FaifoTheme.zoom) : Number.POSITIVE_INFINITY
    // The inset transcript rows keep from the pane's edges either side of that column. Rows,
    // the day divider and the run line all start at transcriptRowX (T-88).
    readonly property real transcriptRowInset: FaifoTheme.px(20, FaifoTheme.zoom)
    function transcriptRowX(paneWidth) {
        return (paneWidth - Math.min(paneWidth, conversationColumnWidth + 2 * transcriptRowInset)) / 2
            + transcriptRowInset
    }
    readonly property int messageCount: messages.count
    property string selectedModel: ""
    property string modelLabel: "Codex default"
    property string selectedEffort: ""
    property var efforts: []
    property string defaultEffort: ""
    function effortLabel(value) {
        const names = {none: "None", minimal: "Minimal", low: "Light", medium: "Medium", high: "High", xhigh: "Extra high", "extra-high": "Extra high", max: "Maximum", ultra: "Ultra"}
        return names[value] || value
    }
    function enabledSkillCount() {
        let count = 0
        for (let skill of agentHost.skills || []) if (skill.enabled) ++count
        return count
    }
    property string selectedProvider: "codex"
    // ADR 0110: the selected provider's setup guide, when it cannot start a turn. A blocking
    // guide holds the message, which sends once the provider is set up.
    readonly property var providerSetup: ((agentHost.providerRuntime || {}).setups || {})[selectedProvider] || null
    readonly property bool providerBlocked: !!providerSetup && providerSetup.blocking === true
    // The selected agent is no longer offered: its conversation reads but takes no message.
    readonly property string retiredNotice: (agentHost.retiredProviders || {})[selectedProvider] || ""
    // Some agents run only with the permission modes their daemon adapter lists.
    readonly property bool copilotUnavailable: (selectedProvider === "copilot" || selectedProvider === "antigravity" || selectedProvider === "grok")
        && !agentHost.sessionRunning && !providerSetup
        && !agentHost.models.some(function(model) {
            return model.provider === selectedProvider && !model.hidden
                && model.permissions && model.permissions.length > 0
        })
    // A provider that cannot start a turn shows its guide above the composer; one that ended a
    // turn shows it at the end of that turn, and the model button carries the warning.
    readonly property bool providerSetupShown: !!providerSetup && providerSetup.composer === true && !hiddenSetups[selectedProvider]
    property var hiddenSetups: ({})
    // The self-install card (install_guide): the selected agent's, the one picked in the
    // chooser, or the chooser itself when the machine has none of them yet.
    property bool choosingAgent: false
    property string pickedAgent: ""
    // Closed while the machine has no agent: the chooser stays away until asked for.
    property bool chooserHidden: false
    readonly property var installs: (agentHost.providerRuntime || {}).installs || {}
    readonly property string installProvider: pickedAgent || selectedProvider
    readonly property bool noAgentInstalled: {
        const listed = Object.keys((agentHost.providerRuntime || {}).providers || {})
            .filter(provider => provider !== "cursor")
        return listed.length > 0 && listed.every(provider => {
            const card = installs[provider]
            return !!card && (card.phase === "install" || card.phase === "node")
        })
    }
    // Picked in the chooser counts as past it.
    readonly property var installCard: choosingAgent || (noAgentInstalled && !pickedAgent)
        ? {phase: "none"} : installs[installProvider] || null
    readonly property bool installShown: !!installCard
        && (installCard.phase === "none"
            ? choosingAgent || !chooserHidden
            : (!hiddenSetups[installProvider]
                && (!(agentHost.providerRuntime.setups || {})[installProvider]
                    || (agentHost.providerRuntime.setups || {})[installProvider].composer === true)))
    function chooseAgent() {
        chooserHidden = false
        choosingAgent = true
        pickedAgent = ""
    }
    function setUpAgent(provider) {
        chooserHidden = false
        choosingAgent = false
        if (!(agentHost.providerRuntime.setups || {})[provider]) {
            openModelPicker()
            return
        }
        const hidden = Object.assign({}, hiddenSetups)
        delete hidden[provider]
        hiddenSetups = hidden
        pickedAgent = provider
    }
    // A held message: the provider it waits for, the conversation's draft scope and the text
    // sent. Switching conversation or editing the draft lets it go; switching provider keeps
    // the draft unsent.
    property var heldMessage: null
    // The provider a composer guide is checking. A check that clears the guide takes its card
    // away, so the answer for Claude, which only a turn can confirm, is said here.
    property string composerCheck: ""
    Connections {
        target: agentHost
        function onProviderChecked(ok, error) {
            const provider = root.composerCheck
            root.composerCheck = ""
            if (ok && provider === "claude" && root.providerReady(provider))
                workspaceToast.show("Checked. Claude confirms the sign-in when it runs your next message.")
        }
    }
    function showProviderSetup() {
        chooserHidden = false
        const hidden = Object.assign({}, hiddenSetups)
        delete hidden[selectedProvider]
        hiddenSetups = hidden
    }
    function hideInstallCard() {
        const ready = !!installCard && installCard.phase === "ready"
        if (ready) {
            agentHost.dismissInstall(installProvider)
            pickedAgent = ""
            return
        }
        const hidden = Object.assign({}, hiddenSetups)
        hidden[installProvider] = true
        // With no agent at all, closing is closing: neither the chooser nor the selected
        // agent's guide takes the closed card's place.
        if (noAgentInstalled) {
            hidden[selectedProvider] = true
            chooserHidden = true
        }
        choosingAgent = false
        hiddenSetups = hidden
        pickedAgent = ""
    }
    // The daemon answered and listed the provider without a guide: not a stopped daemon and
    // not a guide that merely stopped blocking.
    function providerReady(provider) {
        const runtime = agentHost.providerRuntime || {}
        return runtime.gated === true && Object.prototype.hasOwnProperty.call(runtime.providers || {}, provider)
            && !(runtime.setups || {})[provider]
    }
    function sendHeldMessage() {
        const held = heldMessage
        if (!held || !providerReady(held.provider))
            return
        heldMessage = null
        if (held.provider === selectedProvider && held.scope === draftScope && prompt.text === held.text
                && prompt.text.trim().length > 0)
            submitCurrentPrompt()
    }
    Connections {
        target: agentHost
        enabled: root.heldMessage !== null
        function onProviderRuntimeChanged() { root.sendHeldMessage() }
        function onComposerScopeChanged() { root.heldMessage = null }
    }
    Connections {
        target: prompt
        enabled: root.heldMessage !== null
        function onTextChanged() {
            if (root.heldMessage && prompt.text !== root.heldMessage.text)
                root.heldMessage = null
        }
    }
    readonly property string usageProvider: (agentHost.statusProvider || selectedProvider || "codex").toLowerCase()
    readonly property var usageSnapshot: agentHost.usageSnapshot || ({})
    readonly property bool usageMatchesProvider: (usageSnapshot.provider || "") === usageProvider
    readonly property var usageContext: usageMatchesProvider ? (usageSnapshot.context || {}) : ({})
    readonly property var weeklyQuota: usageProvider === "codex" ? (agentHost.weeklyLimit || {}) : ({})
    readonly property var usageLimitRows: {
        if (usageMatchesProvider && usageSnapshot.session && usageSnapshot.session.mode === "api_key") return []
        if (usageMatchesProvider && usageSnapshot.limits && usageSnapshot.limits.length > 0)
            return usageSnapshot.limits
        if (weeklyQuota.available || weeklyQuota.loading)
            return [{id: "weekly", label: "Weekly · all models",
                     usedPercent: weeklyQuota.usedPercent,
                     resetsAt: weeklyQuota.resetsAt,
                     available: weeklyQuota.available}]
        return []
    }
    // What the context figure, percentage, bar and ring are measured against: the provider's
    // window, or the team's limit for this member where that is smaller.
    readonly property real usageContextScale: {
        const window = usageContext.available ? Number(usageContext.limitTokens) || 0 : 0
        return window > 0 && teamContextLimit ? Math.min(teamContextLimit.tokens, window) : Math.max(0, window)
    }
    // A turn can end above the team's limit, so a member's percentage may pass 100.
    readonly property real usageContextPercent: {
        if (!(usageContextScale > 0))
            return 0
        const percent = Math.max(0, Number(usageContext.usedTokens) * 100 / usageContextScale)
        return teamContextLimit ? percent : Math.min(100, percent)
    }
    readonly property real usageRingProgress: {
        if (usageContextScale > 0)
            return Math.min(1, usageContextPercent / 100)
        // Providers name their windows differently, so the ring shows the tightest one.
        let tightest = -1
        for (let row of usageLimitRows)
            if (row.available) tightest = Math.max(tightest, Number(row.usedPercent))
        if (tightest >= 0)
            return Math.max(0, Math.min(1, tightest / 100))
        if (weeklyQuota.available)
            return Math.max(0, Math.min(1, Number(weeklyQuota.usedPercent) / 100))
        return 0
    }
    readonly property bool usageCompactEnabled: usageProvider === "codex"
                                                && providerSupports("codex", "threadCompact")
        && agentHost.agentAvailable
        && !agentHost.sessionRunning
        && usageContext.available === true
        && Number(usageContext.limitTokens) > 0
    property var permissionProfiles: agentHost.permissions
    property string permission: "workspace-write"
    readonly property var currentPermission: {
        for (let p of permissionProfiles) if (p.id === permission) return p
        return {label: "Permissions", elevated: false, id: ""}
    }
    readonly property bool permissionElevated: currentPermission.elevated === true
    readonly property color permissionAccent: permissionElevated
                                              ? (FaifoTheme.t.warning)
                                              : FaifoTheme.t.textSecondary
    function permissionIconSource(profileId) {
        if (profileId === "read-only")
            return "qrc:/agent/icons/lock.svg"
        if (profileId === "workspace-write")
            return "qrc:/agent/icons/folder.svg"
        return "qrc:/agent/icons/shield.svg"
    }
    function permissionLabelColor(profile) {
        if (profile && profile.elevated === true)
            return FaifoTheme.t.warning
        return FaifoTheme.t.textMain
    }
    property bool modelsLoading: false
    function refreshModels() {
        if (!agentHost.agentAvailable || modelsLoading) return
        modelsLoading = true
        agentHost.requestModels()
    }
    function openModelPicker() {
        skillsPopup.close()
        permissionMenu.close()
        usageLimitsPopover.close()
        modelPopup.open()
        if (agentHost.models.length === 0) refreshModels()
    }
    property bool applyingConversationConfiguration: false
    readonly property var slashCommands: agentHost.compactMode ? [
        {id: "model", label: "/model", description: "Choose model and reasoning effort"},
        {id: "permissions", label: "/permissions", description: "Choose access for the next agent turn"},
        {id: "skills", label: "/skills", description: "Manage skills for this workspace"}
    ] : [
        {id: "new", label: "/new", description: "Start a new conversation"},
        {id: "clear", label: "/clear", description: "Clear this chat into a fresh conversation"},
        {id: "compact", label: "/compact", description: "Compact this conversation's context"},
        {id: "handover", label: "/handover", description: "Continue in a new context from a handover note"},
        {id: "terminal", label: "/terminal", description: "Open a new terminal tab"},
        {id: "diff", label: "/diff", description: "Open the current file diff"},
        {id: "model", label: "/model", description: "Choose model and reasoning effort"},
        {id: "permissions", label: "/permissions", description: "Choose access for the next agent turn"},
        {id: "skills", label: "/skills", description: "Manage skills for this workspace"},
        {id: "plan", label: "/plan", description: "Plan a change without editing files"}
    ].filter(function(command) {
        return command.id !== "compact" || root.compactOffered(root.selectedProvider)
    })
    readonly property var visibleSlashCommands: filterSlashCommands(prompt ? prompt.text : "")
    property int selectedSkillSuggestion: 0
    readonly property var activeSkillMention: skillMentionAtCursor(
        prompt ? prompt.text : "", prompt ? prompt.cursorPosition : 0)
    // `$` completes skills, `@` completes files and folders of the conversation worktree, and
    // `#` or `@agent/` completes other conversations' numbers (ADR 0027).
    readonly property var visibleSkillSuggestions: !activeSkillMention.active ? []
        : activeSkillMention.kind === "file"
            ? (agentHost.fileMentionRevision, agentHost.fileMentionSuggestions(activeSkillMention.query))
            : activeSkillMention.kind === "conversation"
                ? (agentHost.conversations, agentHost.conversationMentionSuggestions(activeSkillMention.query, activeSkillMention.prefix))
                : agentHost.skillSuggestions(activeSkillMention.query)
    property var drafts: ({})
    property string draftScope: ""
    property var questionDrafts: ({})
    property var questionDraftOrder: []
    readonly property int maximumQuestionDrafts: 64
    function questionDraftKey(messageKey) {
        return transcriptScope + "\n" + messageKey
    }
    function questionDraftFor(messageKey) {
        return questionDrafts[questionDraftKey(messageKey)] || ({})
    }
    function saveQuestionDraft(messageKey, answers, questionIndex, otherAnswers) {
        if (!messageKey) return
        const key = questionDraftKey(messageKey)
        const updated = Object.assign({}, questionDrafts)
        updated[key] = {
            answers: Object.assign({}, answers || {}),
            questionIndex: questionIndex,
            otherAnswers: Object.assign({}, otherAnswers || {})
        }
        questionDrafts = updated
        const nextOrder = questionDraftOrder.filter(candidate => candidate !== key)
        nextOrder.push(key)
        while (nextOrder.length > maximumQuestionDrafts) {
            const evicted = nextOrder.shift()
            const bounded = Object.assign({}, questionDrafts)
            delete bounded[evicted]
            questionDrafts = bounded
        }
        questionDraftOrder = nextOrder
    }
    function clearQuestionDraft(messageKey) {
        const key = questionDraftKey(messageKey)
        const updated = Object.assign({}, questionDrafts)
        delete updated[key]
        questionDrafts = updated
        questionDraftOrder = questionDraftOrder.filter(candidate => candidate !== key)
    }
    function saveAndRestoreDraft() {
        drafts[draftScope] = {text: prompt.text}
        agentHost.saveComposerDraft(draftScope, prompt.text)
        draftScope = agentHost.composerScope
        const draft = drafts[draftScope]
        prompt.text = draft ? draft.text : agentHost.composerDraft(draftScope)
    }
    Timer {
        id: composerDraftSaveTimer
        interval: 250
        onTriggered: agentHost.saveComposerDraft(root.draftScope, prompt.text)
    }
    Connections {
        target: agentHost
        function onSteeringAccepted(scope, text) {
            if (scope === root.draftScope) {
                if (prompt.text.trim() === text) prompt.clear()
            } else if (root.drafts[scope] && root.drafts[scope].text.trim() === text) {
                root.drafts[scope].text = ""
                agentHost.saveComposerDraft(scope, "")
            }
        }
        function onAgentAvailableChanged() {
            if (agentHost.agentAvailable)
                root.refreshModels()
        }
        function onModelsChanged() {
            root.modelsLoading = false
            root.applyConversationConfiguration()
        }
        function onConversationConfigurationChanged() { root.applyConversationConfiguration() }
        function onModelConfigurationFinished(error) { if (!error) modelPopup.close() }
        function onSessionChanged() {
            if (!agentHost.sessionRunning && transcript) {
                transcript.streamingViewportPrepared = false
                transcript.streamingTailRequested = false
            }
            if (agentHost.sessionRunning && transcript && transcript.followTail)
                Qt.callLater(root.restoreTranscriptPosition)
        }
        function onComposerScopeChanged() { root.saveAndRestoreDraft() }
        function onRestoringChanged() {
            if (!agentHost.restoring) return
            modelPopup.close()
            permissionMenu.close()
            skillsPopup.close()
            imagePreview.close()
        }
    }

    function modelMatchesId(candidate, modelId) {
        if (!candidate || !modelId)
            return false
        if (candidate.model === modelId || candidate.id === modelId)
            return true
        for (let effort of (candidate.efforts || []))
            if (effort.model === modelId)
                return true
        return false
    }

    function modelForId(modelId) {
        if (!modelId)
            return null
        const preferred = agentHost.conversationProvider || selectedProvider
        let anyMatch = null
        for (let candidate of agentHost.models) {
            if (!modelMatchesId(candidate, modelId)) continue
            if (preferred && candidate.provider === preferred) return candidate
            if (!anyMatch) anyMatch = candidate
        }
        return preferred === "copilot" || preferred === "antigravity" || preferred === "grok" ? null : anyMatch
    }

    // ADR 0114 T-2: the agent the team moves this member to (team.provider.set). It takes
    // over with the member's next turn: an idle member's composer already shows it, a working
    // member's says it comes after this turn.
    readonly property var teamPendingSwitch: {
        let sessionId = ""
        for (const conversation of agentHost.conversations || [])
            if (conversation.active)
                sessionId = conversation.sessionId || ""
        const role = sessionId ? (agentHost.teamRoles || {})[sessionId] : null
        return role && role.pending_switch && role.pending_switch.provider ? role.pending_switch : null
    }
    // The context limit the daemon holds a team member to, as {role, tokens, reviewing}, or null. A leader
    // and a reviewer compact after a turn above it, on Codex and Claude (ADR 0139); a developer
    // starts a new context on a later wake (ADR 0114 §11).
    readonly property var teamContextLimit: {
        let sessionId = ""
        for (const conversation of agentHost.conversations || [])
            if (conversation.active)
                sessionId = conversation.sessionId || ""
        const role = sessionId ? (agentHost.teamRoles || {})[sessionId] : null
        if (!role || !(Number(role.context_limit) > 0)
                || (role.role !== "developer" && usageProvider !== "codex" && usageProvider !== "claude"))
            return null
        return {role: role.role, tokens: Number(role.context_limit),
                reviewing: role.unfinished_review === true}
    }
    readonly property bool teamSwitchWaits: !!teamPendingSwitch && agentHost.sessionRunning
    readonly property string teamSwitchKey: teamPendingSwitch
        ? [teamPendingSwitch.provider, teamPendingSwitch.model || "", teamPendingSwitch.effort || "", teamSwitchWaits].join("/")
        : ""
    onTeamSwitchKeyChanged: applyConversationConfiguration()
    function teamSwitchModel(change) {
        // An empty model is the provider's default.
        let fallback = null
        for (let candidate of agentHost.models) {
            if (candidate.provider !== change.provider || candidate.hidden) continue
            if (change.model) {
                if (modelMatchesId(candidate, change.model)) return candidate
            } else if (candidate.isDefault) {
                return candidate
            } else if (!fallback) {
                fallback = candidate
            }
        }
        return change.model ? null : fallback
    }
    function teamSwitchText() {
        const change = teamPendingSwitch
        if (!change) return ""
        const model = teamSwitchModel(change)
        const name = model ? model.displayName : (change.model || "")
        const provider = providerTitle(change.provider)
        const prefix = new RegExp("^" + provider + "\\s+", "i")
        const shortName = name.replace(prefix, "")
        return provider + (shortName ? " · " + shortName : "")
    }

    function providerTitle(provider) {
        if (provider === "claude") return "Claude"
        if (provider === "cursor") return "Cursor"
        if (provider === "copilot") return "GitHub Copilot"
        if (provider === "antigravity") return "Google Antigravity"
        if (provider === "grok") return "Grok Build"
        return "Codex"
    }
    function composerModelText() {
        const provider = providerTitle(root.selectedProvider)
        // A retired agent runs no model; the label must not keep another agent's.
        if (root.retiredNotice !== "") return provider
        let name = root.modelLabel || root.selectedModel || "Default"
        const prefix = new RegExp("^" + provider + "\\s+", "i")
        name = name.replace(prefix, "")
        if (!name) name = "Default"
        const text = provider + " · " + name + (root.selectedEffort ? "   " + root.effortLabel(root.selectedEffort) : "")
        return root.teamSwitchWaits ? text + "  →  " + root.providerTitle(root.teamPendingSwitch.provider) + " after this turn" : text
    }
    function composerModelTooltip() {
        const provider = providerTitle(root.selectedProvider)
        if (root.retiredNotice !== "") return provider
        let name = root.modelLabel || root.selectedModel || "Default"
        const prefix = new RegExp("^" + provider + "\\s+", "i")
        name = name.replace(prefix, "")
        const effort = root.selectedEffort ? " · " + root.effortLabel(root.selectedEffort) : ""
        const waiting = root.teamSwitchWaits
            ? "\nThe team moves this member to " + root.teamSwitchText() + " after this turn." : ""
        if (root.selectedProvider === "cursor" && (root.selectedModel === "auto" || name.toLowerCase() === "auto"))
            return provider + " · Auto" + effort + " — Cursor chooses the model for this turn" + waiting
        return provider + " · " + name + effort + waiting
    }

    function publishConversationConfiguration() {
        if (!applyingConversationConfiguration) {
            agentHost.updateConversationConfiguration(selectedModel, selectedEffort, permission, selectedProvider)
        }
    }

    function applyConversationConfiguration() {
        applyingConversationConfiguration = true
        // An idle member's next turn runs on the agent its team switched it to.
        const switched = teamPendingSwitch && !teamSwitchWaits ? teamPendingSwitch : null
        const switchedModel = switched ? teamSwitchModel(switched) : null
        const configuredModel = switched ? (switchedModel ? switchedModel.model : (switched.model || ""))
                                         : (agentHost.conversationModel || "")
        const configuredProvider = switched ? switched.provider : (agentHost.conversationProvider || "").toLowerCase()
        const model = switchedModel || modelForId(configuredModel)
        if (model && (!configuredProvider || model.provider === configuredProvider)) {
            selectModel(model, false)
        } else if (configuredModel) {
            selectedProvider = configuredProvider || selectedProvider || "codex"
            selectedModel = configuredModel
            modelLabel = configuredModel
            efforts = []
            defaultEffort = ""
        } else if (configuredProvider) {
            // No model yet: the provider's default, not a model another provider left behind.
            const providerDefault = teamSwitchModel({provider: configuredProvider})
            if (providerDefault) {
                selectModel(providerDefault, false)
            } else if (selectedProvider !== configuredProvider) {
                selectedProvider = configuredProvider
                selectedModel = ""
                modelLabel = ""
                efforts = []
                defaultEffort = ""
            }
        }
        const configuredEffort = switched ? (switched.effort || "") : (agentHost.conversationEffort || "")
        selectedEffort = configuredEffort || (model ? (defaultEffort || selectedEffort) : selectedEffort) || ""
        if (!configuredEffort && model) {
            for (let effort of (model.efforts || [])) {
                if (effort.model === configuredModel) {
                    selectedEffort = effort.id
                    break
                }
            }
        }
        permission = agentHost.conversationPermission || "workspace-write"
        let permissionSupported = false
        for (let profile of permissionProfiles) if (profile.id === permission) permissionSupported = true
        if (!permissionSupported) permission = model && model.defaultPermission ? model.defaultPermission : "workspace-write"
        applyingConversationConfiguration = false
    }

    function selectModel(model, persist) {
        if (!model) return
        const changed = selectedProvider !== model.provider || selectedModel !== model.model
        let permissionSupported = false
        for (let profile of model.permissions) if (profile.id === permission) permissionSupported = true
        if (!permissionSupported) permission = model.defaultPermission
        selectedProvider = model.provider
        permissionProfiles = model.permissions
        selectedModel = model.model
        modelLabel = model.displayName
        efforts = model.supportedReasoningEfforts
        defaultEffort = model.defaultReasoningEffort
        if (changed) selectedEffort = defaultEffort
        if (persist !== false) publishConversationConfiguration()
    }

    function focusPrompt() {
        if (agentHost.agentAvailable && !agentHost.transcriptOnly)
            prompt.forceActiveFocus()
    }

    function useSuggestion(text) {
        prompt.text = text
        prompt.cursorPosition = prompt.length
        prompt.forceActiveFocus()
    }

    // Capability names come from the daemon's provider.runtime_status (ADR 0015).
    function providerSupports(provider, capability) {
        const runtime = agentHost.providerRuntime || {}
        if (runtime.gated !== true) return true
        const capabilities = (runtime.providers || {})[provider] || []
        return capabilities.indexOf(capability) !== -1
    }

    // An ACP agent names its commands per conversation, so its /compact follows the open one.
    function compactOffered(provider) {
        return providerSupports(provider, "threadCompact")
            || (provider.length > 0 && agentHost.compactCommandProvider === provider)
    }

    function filterSlashCommands(text) {
        const value = (text || "").trim()
        if (!value.startsWith("/"))
            return []
        const needle = value.substring(1).toLocaleLowerCase()
        return slashCommands.filter(function(command) {
            return command.id.indexOf(needle) !== -1 || command.label.indexOf(value) === 0
        })
    }

    function slashCommandForText(text) {
        const value = (text || "").trim()
        for (let command of slashCommands) {
            if (value === command.label || value.startsWith(command.label + " "))
                return command
        }
        return null
    }

    function isSkillNameCharacter(character) {
        return character.length > 0 && /[A-Za-z0-9_.:-]/.test(character)
    }

    function skillMentionAtCursor(text, cursorPosition) {
        const value = text || ""
        const cursor = Math.max(0, Math.min(cursorPosition, value.length))
        const inactive = {active: false, kind: "", start: cursor, end: cursor, query: ""}
        let fileStart = cursor - 1
        while (fileStart >= 0 && /[^\s@"$]/.test(value.charAt(fileStart))) --fileStart
        if (fileStart >= 0 && value.charAt(fileStart) === "@"
                && (fileStart === 0 || /[\s(\[{'"]/.test(value.charAt(fileStart - 1)))) {
            let fileEnd = cursor
            while (fileEnd < value.length && /[^\s@"$]/.test(value.charAt(fileEnd))) ++fileEnd
            const query = value.substring(fileStart + 1, cursor)
            // `@agent/4821` names a conversation the way its header shows it, like `#4821`.
            if (query.startsWith("agent/"))
                return {active: true, kind: "conversation", prefix: "@agent/", start: fileStart,
                        end: fileEnd, query: query.substring(6)}
            return {active: true, kind: "file", start: fileStart, end: fileEnd, query: query}
        }
        let numberStart = cursor - 1
        while (numberStart >= 0 && /[^\s#@$]/.test(value.charAt(numberStart))) --numberStart
        if (numberStart >= 0 && value.charAt(numberStart) === "#"
                && (numberStart === 0 || /[\s(\[{'"]/.test(value.charAt(numberStart - 1)))) {
            let numberEnd = cursor
            while (numberEnd < value.length && /[^\s#@$]/.test(value.charAt(numberEnd))) ++numberEnd
            return {active: true, kind: "conversation", prefix: "#", start: numberStart, end: numberEnd,
                    query: value.substring(numberStart + 1, cursor)}
        }
        let start = cursor - 1
        while (start >= 0 && isSkillNameCharacter(value.charAt(start))) --start
        if (start < 0 || value.charAt(start) !== "$")
            return inactive
        if (start > 0 && /[A-Za-z0-9_$]/.test(value.charAt(start - 1)))
            return inactive
        let end = cursor
        while (end < value.length && isSkillNameCharacter(value.charAt(end))) ++end
        return {active: true, kind: "skill", start: start, end: end,
                query: value.substring(start + 1, cursor)}
    }

    function applySkillSuggestion(skill) {
        if (!skill || !activeSkillMention.active) return
        // A folder stays open for completion so its children can be picked next.
        const insertion = (skill.mention || ("$" + skill.name)) + (skill.directory ? "" : " ")
        const start = activeSkillMention.start
        prompt.remove(start, activeSkillMention.end)
        prompt.insert(start, insertion)
        prompt.cursorPosition = start + insertion.length
        selectedSkillSuggestion = 0
        root.focusPrompt()
    }

    function applySlashCommand(command) {
        if (command.id === "compact" || command.id === "handover") {
            if (agentHost.sessionRunning) {
                agentHost.steerPrompt(command.label)
                return
            }
            agentHost.submitConfiguredPrompt(command.label, {provider: selectedProvider})
            if (agentHost.sessionRunning) prompt.clear()
            root.focusPrompt()
            return
        }
        prompt.clear()
        if (command.id === "new" || command.id === "clear") {
            agentHost.requestClearSession()
        } else if (command.id === "terminal") {
            agentHost.requestTerminal()
        } else if (command.id === "diff") {
            agentHost.requestCurrentFileDiff()
        } else if (command.id === "model") {
            root.openModelPicker()
            return
        } else if (command.id === "permissions") {
            permissionMenu.open()
        } else if (command.id === "skills") {
            agentHost.refreshSkills()
            skillsPopup.open()
        } else if (command.id === "plan") {
            prompt.text = "/plan "
            prompt.cursorPosition = prompt.text.length
        }
        root.focusPrompt()
    }

    function appendMessage(kind, body, meta, filePath, itemId) {
        messages.append({
            "kind": kind,
            "body": body,
            "imageSources": [],
            "fileStats": [],
            "meta": meta || "",
            "filePath": filePath || "",
            "itemId": itemId || "",
            "subtype": "",
            "command": "",
            "running": false
        })
    }

    function displayMessageBody(kind, text) {
        return text || ""
    }

    ModelPicker {
        id: modelPopup
        viewport: root
        anchorItem: modelButton
        models: agentHost.models
        // Between turns a conversation may move to another provider; not mid-turn.
        efforts: root.efforts
        selectedModel: root.selectedModel
        selectedEffort: root.selectedEffort
        selectedProvider: root.selectedProvider
        defaultEffort: root.defaultEffort
        loading: root.modelsLoading
        available: agentHost.agentAvailable
        effortLabel: root.effortLabel
        configurationRevision: agentHost.conversationConfigurationRevision
        compactWindow: agentHost.conversationCompactWindow
        compactSupported: agentHost.compactWindowSupported
        modelCapacity: Number(root.usageContext.limitTokens) || 0
        applying: agentHost.modelConfigurationApplying
        applyError: agentHost.modelConfigurationError
        blockedReason: {
            if (!agentHost.configurationWritable) return qsTr("Reconnect to the desktop before applying.")
            return ""
        }
        onApplyRequested: function(model, effort, provider, changes) {
            agentHost.applyModelConfiguration(model, effort, provider, changes)
        }
        onRefreshRequested: root.refreshModels()
        onSetupGuideRequested: function(provider) {
            modelPopup.close()
            setupGuideDialog.provider = provider
            setupGuideDialog.open()
        }
    }

    // A provider's setup guide from Model & context (Show setup steps). It closes once the
    // provider is fixed.
    Kit.FaifoDialog {
        id: setupGuideDialog
        objectName: "providerSetupDialog"
        property string provider: ""
        readonly property var setup: ((agentHost.providerRuntime || {}).setups || {})[provider] || null
        onSetupChanged: if (!setup && visible) close()
        title: setup ? setup.title : ""
        Loader {
            Layout.fillWidth: true
            active: !!setupGuideDialog.setup && !setupGuideDialog.setup.install
            visible: active
            sourceComponent: AgentProviderSetupCard {
                shell: root
                setup: setupGuideDialog.setup
                inDialog: true
            }
        }
        Loader {
            Layout.fillWidth: true
            active: !!setupGuideDialog.setup && !!setupGuideDialog.setup.install
            visible: active
            sourceComponent: AgentInstallCard {
                shell: root
                install: setupGuideDialog.setup && setupGuideDialog.setup.install || ({})
                inDialog: true
            }
        }
        actions: [
            Kit.FaifoButton {
                text: "Close"
                variant: FaifoTheme.ButtonVariant.Ghost
                onClicked: setupGuideDialog.reject()
            }
        ]
    }

    TerminalAttachmentPreview {
        id: terminalAttachmentPreview
    }

    UsageLimitsPopover {
        id: usageLimitsPopover
        parent: Overlay.overlay
        workspace: root
        contextUsage: root.usageContext
        limitRows: root.usageLimitRows
        claude: root.usageProvider === "claude"
        sessionUsage: root.usageMatchesProvider ? (root.usageSnapshot.session || {}) : ({})
        accountUsage: agentHost.claudeAccountUsage || ({})
        onAccountRefreshRequested: agentHost.requestClaudeAccountUsage()
        compactEnabled: root.usageCompactEnabled
        teamLimit: root.teamContextLimit
        scaleTokens: root.usageContextScale
        contextPercent: root.usageContextPercent
        turnRunning: agentHost.sessionRunning
        function positionPopover() {
            const overlay = Overlay.overlay
            const pos = usageRingButton.mapToItem(overlay, 0, 0)
            x = Math.max(8, Math.min(overlay.width - width - 8,
                                     pos.x + usageRingButton.width - width))
            y = Math.max(8, Math.min(overlay.height - height - 8, pos.y - height - 8))
        }
        onHeightChanged: if (visible) Qt.callLater(positionPopover)
        Connections {
            target: usageLimitsPopover.parent
            function onHeightChanged() { if (usageLimitsPopover.visible) Qt.callLater(usageLimitsPopover.positionPopover) }
            function onWidthChanged() { if (usageLimitsPopover.visible) Qt.callLater(usageLimitsPopover.positionPopover) }
        }
        onAboutToShow: {
            if (readsAccountOnOpen) agentHost.requestClaudeAccountUsage()
            Qt.callLater(positionPopover)
        }
        onCompactRequested: {
            close()
            agentHost.submitConfiguredPrompt("/compact", {provider: "codex"})
        }
    }

    // The image viewer over the whole window, as the mock opens a capture or an image file.
    // The workspace is a Quick window inside the desktop's window, and a popup cannot leave
    // it, so the viewer has a frameless window of its own over the top-level window.
    Window {
        id: imageWindow
        objectName: "imageWindow"
        flags: Qt.Tool | Qt.FramelessWindowHint
        color: "transparent"
        transientParent: null
        visible: false
        // Whether the window covers the desktop's window. macOS can show the window a little
        // smaller than asked; until it is put right the viewer is not drawn, so it never
        // opens short of the right and bottom edges and then jumps to full size.
        property bool placed: false
        property int refollows: 0
        function follow() {
            const area = agentHost.hostWindowGeometry()
            if (area.width <= 0 || area.height <= 0)
                return
            x = area.x
            y = area.y
            width = area.width
            height = area.height
        }
        function covers() {
            const area = agentHost.hostWindowGeometry()
            return area.width <= 0 || area.height <= 0
                || (x === area.x && y === area.y && width === area.width && height === area.height)
        }
        // Puts a window that drifted off the desktop's window back at once, a few times per
        // drift so the window manager cannot hold it in a loop; the timer below covers the rest.
        function settle() {
            if (!visible)
                return
            if (covers()) {
                placed = true
                refollows = 0
            } else if (refollows < 3) {
                refollows++
                follow()
            }
        }
        function present() {
            placed = false
            refollows = 0
            follow()
            show()
            raise()
            requestActivate()
            settle()
            placeLimit.restart()
        }
        onXChanged: if (visible) Qt.callLater(settle)
        onYChanged: if (visible) Qt.callLater(settle)
        onWidthChanged: if (visible) Qt.callLater(settle)
        onHeightChanged: if (visible) Qt.callLater(settle)
        onVisibleChanged: if (!visible) placed = false
        Binding {
            target: imageWindow.contentItem
            property: "opacity"
            value: imageWindow.placed ? 1 : 0
        }
        // A window the window manager keeps smaller still shows the viewer.
        Timer {
            id: placeLimit
            interval: 200
            onTriggered: imageWindow.placed = true
        }
        // The desktop's window can move, resize or turn full screen while the viewer is open.
        Timer {
            interval: 250
            repeat: true
            running: imageWindow.visible
            onTriggered: {
                imageWindow.refollows = 0
                imageWindow.follow()
            }
        }
        Kit.FaifoLightbox {
            id: imagePreview
            objectName: "imagePreview"
            tools: Kit.FaifoTheme.LightboxTool.ZoomOut | Kit.FaifoTheme.LightboxTool.ZoomLevel
                   | Kit.FaifoTheme.LightboxTool.ZoomIn | Kit.FaifoTheme.LightboxTool.Rotate
                   | Kit.FaifoTheme.LightboxTool.Copy | Kit.FaifoTheme.LightboxTool.Download
                   | Kit.FaifoTheme.LightboxTool.Print | Kit.FaifoTheme.LightboxTool.Fullscreen
            readonly property url imageSource: item ? item.source : ""
            // Opens image URLs at `index`; each is captioned with its file name.
            function showImages(sources, index) {
                const wanted = String((sources || [])[index || 0]);
                // An image another machine has not sent yet has nothing to open.
                const shown = (sources || []).map(source => ({
                    origin: String(source),
                    source: agentHost.shownImage(source).toString(),
                    caption: agentHost.imageCaption(source)
                })).filter(entry => entry.source.length > 0);
                if (shown.length === 0)
                    return;
                items = shown;
                imageWindow.present();
                openAt(Math.max(0, shown.findIndex(entry => entry.origin === wanted)));
            }
            // Opens items that carry their own caption: [{ source, caption }].
            function showItems(list, index) {
                items = list || [];
                imageWindow.present();
                openAt(index || 0);
            }
            // A Mermaid diagram opened before its dark rendering was ready takes it once drawn,
            // while the viewer still shows that diagram.
            function refreshMermaid() {
                const shown = item;
                if (!opened || !shown || !shown.diagram)
                    return;
                const next = agentHost.mermaidViewerImage(shown.diagram);
                if (!next.source || String(next.source) === String(shown.source))
                    return;
                const list = items.slice();
                list[currentIndex] = next;
                items = list;
            }
            onClosed: imageWindow.hide()
            onToolTriggered: tool => {
                if (!item)
                    return;
                if (tool === Kit.FaifoTheme.LightboxTool.Copy)
                    imageToast.show(agentHost.copyImage(item.source, rotationAngle) ? "Copied the image" : "The image could not be copied");
                else if (tool === Kit.FaifoTheme.LightboxTool.Download) {
                    const saved = agentHost.saveImageToDownloads(item.source);
                    imageToast.show(saved ? "Saved " + saved.split("/").pop() + " to Downloads" : "The image could not be saved");
                } else if (tool === Kit.FaifoTheme.LightboxTool.Print)
                    agentHost.printImage(item.source, rotationAngle, item.caption);
                else if (tool === Kit.FaifoTheme.LightboxTool.Fullscreen)
                    agentHost.toggleWindowFullScreen();
            }
        }
        Kit.FaifoToast {
            id: imageToast
            objectName: "imageToast"
        }
    }
    Connections {
        target: agentHost
        function onMermaidChanged() { imagePreview.refreshMermaid() }
    }
    Connections {
        target: agentHost.scheduleBridge
        enabled: agentHost.scheduleBridge !== null
        ignoreUnknownSignals: true
        function onCreated() { prompt.clear() }
        function onSendFailed(message) { workspaceToast.show(message) }
        function onToastRequested(message, scheduleId) {
            scheduleFailureToast.scheduleId = scheduleId
            scheduleFailureToast.show(message)
        }
    }
    Kit.FaifoToast {
        id: scheduleFailureToast
        objectName: "scheduleFailureToast"
        property string scheduleId: ""
        bottomAvoidance: workspaceToast.bottomAvoidance
        contentItem: RowLayout {
            spacing: scheduleFailureToast.recipe.spacing
            FaifoIcon {
                Layout.alignment: Qt.AlignVCenter
                name: "error"
                box: scheduleFailureToast.recipe.iconSize
                color: scheduleFailureToast.recipe.text
            }
            Text {
                objectName: "scheduleFailureReason"
                Layout.maximumWidth: Math.max(FaifoTheme.px(180, FaifoTheme.zoom), Math.min(FaifoTheme.px(520, FaifoTheme.zoom), (scheduleFailureToast.parent ? scheduleFailureToast.parent.width : 900) - FaifoTheme.px(220, FaifoTheme.zoom)))
                text: scheduleFailureToast.text
                wrapMode: Text.Wrap
                color: scheduleFailureToast.recipe.text
                font.family: FaifoTheme.fontFamily
                font.pixelSize: scheduleFailureToast.recipe.fontPixels
            }
            FaifoButton {
                objectName: "scheduleFailureOpen"
                text: "Open schedule"
                onClicked: {
                    const bridge = agentHost.scheduleBridge
                    if (bridge)
                        bridge.openSchedule(scheduleFailureToast.scheduleId)
                    scheduleFailureToast.close()
                }
            }
        }
    }
    Kit.FaifoToast {
        id: workspaceToast
        objectName: "workspaceToast"
        bottomAvoidance: {
            if (!composerArea.visible)
                return 0
            // mapToItem does not establish binding dependencies on ancestor geometry.
            for (let item = composerArea; item; item = item.parent) {
                item.y; item.height; item.scale; item.rotation
            }
            for (let item = parent; item; item = item.parent) {
                item.y; item.height; item.scale; item.rotation
            }
            return Math.max(0, parent.height - composerArea.mapToItem(parent, 0, 0).y)
        }
    }

    function openTranscriptFind() {
        if (transcript)
            transcript.openFind()
    }

    function transcriptFindStep(backwards) {
        if (!transcript)
            return
        if (!transcript.findOpen || transcript.findQuery.length === 0) {
            transcript.openFind()
            return
        }
        if (backwards)
            transcript.findPrevious()
        else
            transcript.findNext()
    }

    // Standalone workspaces handle Find here. Hosts with Edit > Find actions (the desktop
    // window) route those to the transcript themselves; a second shortcut for the same
    // sequence would make both ambiguous so that neither fires.
    Shortcut {
        sequences: [StandardKey.Find]
        context: Qt.WindowShortcut
        enabled: !!root.transcript && root.visible && !agentHost.findActionsProvided
        onActivated: root.openTranscriptFind()
    }
    Shortcut {
        sequences: [StandardKey.FindNext]
        context: Qt.WindowShortcut
        enabled: !!root.transcript && root.visible && !agentHost.findActionsProvided
        onActivated: root.transcriptFindStep(false)
    }
    Shortcut {
        sequences: [StandardKey.FindPrevious]
        context: Qt.WindowShortcut
        enabled: !!root.transcript && root.visible && !agentHost.findActionsProvided
        onActivated: root.transcriptFindStep(true)
    }

    function conversationCopyText() {
        return agentHost.transcriptCopyText()
    }

    property var transcriptPositions: ({})
    property string transcriptScope: ""
    property var transcriptAnchor: null
    property var transcript: null
    property var transcriptWheel: null
    property var transcriptScrollBar: null
    property bool restoringTranscript: false
    property bool settlingTranscript: false
    property bool updatingTranscript: false
    property int transcriptUpdateRevision: 0
    property int transcriptInputRevision: 0
    // Shared counter for transcript history request tokens (see TranscriptView).
    property int transcriptHistoryRequestSerial: 0
    // True from a wheel event until the event loop turns over, covering the
    // synchronous Flickable motion that the event itself produces.
    property bool transcriptWheelEventPending: false
    // Test hook: deferred Markdown refreshes that captured a fresh anchor.
    property int transcriptRenderAnchorCaptures: 0
    // Layout trace only: offset at the last frame the trace recorded.
    property real transcriptTracedOffset: 0
    // What the reader saw move: the screen displacement of the row read on the
    // previous frame, accumulated. contentY also moves when rows above are
    // measured or history is prepended, which the reader never sees.
    property string transcriptTracedReaderKey: ""
    property real transcriptTracedReaderY: 0
    property real transcriptTracedReaderOffset: 0
    // Phase of the previous traced frame: the first idle frame after a gesture
    // still carries the gesture's last motion.
    property string transcriptTracedPhase: "idle"

    function traceReaderOffset() {
        const geometry = transcript.geometry
        if (!geometry) return transcript.contentY - transcript.originY
        const previous = geometry.rowForKey(transcriptTracedReaderKey)
        if (previous >= 0)
            transcriptTracedReaderOffset -= (transcript.rowTop(previous) - transcript.contentY)
                                            - transcriptTracedReaderY
        const row = transcript.readingRow()
        transcriptTracedReaderKey = row >= 0 ? geometry.keyAt(row) : ""
        transcriptTracedReaderY = row >= 0 ? transcript.rowTop(row) - transcript.contentY : 0
        return transcriptTracedReaderOffset
    }

    function traceTranscript(event, details) {
        if (!agentHost.layoutTraceEnabled || !transcript) return
        const values = details || {}
        values.contentY = transcript.contentY
        values.originY = transcript.originY
        values.contentHeight = transcript.contentHeight
        values.viewportHeight = transcript.height
        values.followTail = transcript.followTail
        values.moving = transcript.scrolling
        values.restoring = restoringTranscript
        values.settling = settlingTranscript
        values.anchorOffset = transcriptAnchor ? transcriptAnchor.offset : 0
        values.wheelActive = transcriptWheel ? transcriptWheel.active : false
        values.opacity = transcript.opacity
        agentHost.traceLayout(event, values)
    }

    // One presented frame. "frame-presented" is kept verbatim for the existing
    // trace consumers; the two metric events are separate so that the reducer
    // never has to guess which frames it is allowed to difference.
    function traceTranscriptFrame() {
        if (!agentHost.layoutTraceEnabled || !transcript) return
        traceTranscript("frame-presented", {})
        const phase = transcript.tracedGesturePhase()
        const offset = transcript.contentY - transcript.originY
        const previousReaderOffset = transcriptTracedReaderOffset
        const previousReaderKey = transcriptTracedReaderKey
        const readerOffset = traceReaderOffset()
        const previousPhase = transcriptTracedPhase
        transcriptTracedPhase = phase
        // The defect in one record: the reader touched nothing and the line
        // they were reading moved on screen.
        if (phase === "idle" && previousPhase === "idle" && !transcript.followTail
                && Math.abs(readerOffset - previousReaderOffset) > 2)
            traceTranscript("reader-jump", {delta: readerOffset - previousReaderOffset,
                                            key: previousReaderKey})
        // An idle frame that nevertheless moved is the purest form of the defect:
        // the reader touched nothing and the page went somewhere. Skipping those
        // frames would drop that motion out of the path entirely, so idle is
        // silent only while it is genuinely still.
        const moved = Math.abs(offset - transcriptTracedOffset) > 0.5
        if (phase === "idle" && !moved) return
        transcriptTracedOffset = offset
        // M1 and M3: signed position, measured against originY so that a history
        // page prepended above the viewport does not read as motion.
        traceTranscript("gesture-frame", {phase: phase,
                                          direction: transcriptWheel ? transcriptWheel.direction : 0,
                                          offset: offset,
                                          readerOffset: readerOffset})
        // One sample per frame is what the reader sees; a row that enters, leaves
        // and enters again between two frames was never on screen twice.
        const census = transcript.tracedRowCensus()
        traceTranscript("row-visibility", {phase: phase,
                                           keys: census.keys,
                                           collapsedRealized: census.collapsedRealized,
                                           collapsedInViewport: census.collapsedInViewport,
                                           collapsedInSpan: census.collapsedInSpan,
                                           indexSpan: census.indexSpan,
                                           listContentHeight: census.listContentHeight,
                                           geometryTotal: census.geometryTotal,
                                           geometryRows: census.geometryRows,
                                           geometryMeasured: census.geometryMeasured,
                                           geometryMismatches: census.geometryMismatches})
    }

    // When a changed conversation was switched in and hidden to settle, and
    // the longest it may stay hidden.
    property double transcriptSettleStarted: 0
    readonly property int transcriptSettleDeadline: 250
    Timer {
        id: transcriptSettleTimer
        interval: 32
        onTriggered: {
            root.restoreTranscriptPosition()
            if (!running) {
                root.traceTranscript("settle-end", {durationMs: Date.now() - root.transcriptSettleStarted})
                root.settlingTranscript = false
            }
        }
    }

    // Jump to the newest message. From far above, scrolling there would sweep
    // through everything in between and settle row by row as heights arrive, so
    // the transcript is hidden, placed at the bottom and shown again once the
    // rows there have their real heights: the reader sees the bottom, not the trip.
    function jumpToLatest() {
        if (!transcript || !transcript.messageModel || transcript.messageModel.count === 0)
            return
        const far = !!agentHost.historyState.hasNewer
            || transcript.contentBelow() > 2 * transcript.height
        beginTranscriptInput()
        transcript.noteTranscriptInput()
        transcript.cancelFlick()
        transcript.wheelGlideRemaining = 0
        transcript.resetNewMessageCount()
        transcript.followTail = true
        transcript.streamingTailRequested = true
        if (far) {
            settlingTranscript = true
            transcriptJumpFrames = 0
            transcriptJumpTimer.restart()
        }
        if (agentHost.historyState.hasNewer) {
            agentHost.loadLatestMessages()
            return
        }
        restoringTranscript = true
        transcript.positionViewAtEnd()
        restoringTranscript = false
        settleTranscriptTail()
    }
    property int transcriptJumpFrames: 0
    Timer {
        id: transcriptJumpTimer
        interval: 16
        onTriggered: {
            const view = root.transcript
            if (!view || !view.followTail) {
                root.settlingTranscript = false
                return
            }
            ++root.transcriptJumpFrames
            root.restoringTranscript = true
            view.positionViewAtEnd()
            root.restoringTranscript = false
            // Shown once the rows on screen are measured and the newest window has
            // arrived, or after half a second (three when a window is loading).
            // A blank transcript for seconds reads as lost content; past the
            // limit the bottom shows while the newest window is still arriving.
            const loading = !!agentHost.historyState.loading
            const limit = loading ? 60 : 30
            if ((!loading && view.visibleRowsMeasured()) || root.transcriptJumpFrames >= limit) {
                root.traceTranscript("jump-latest-shown", {frames: root.transcriptJumpFrames, loading: loading,
                                                           measured: view.visibleRowsMeasured()})
                root.settlingTranscript = false
                root.settleTranscriptTail()
                return
            }
            restart()
        }
    }
    // Cmd+Down (Ctrl+Down elsewhere). In a text field whose cursor is not at the
    // end, the keys keep their text meaning.
    Shortcut {
        sequences: ["Ctrl+Down"]
        context: Qt.WindowShortcut
        enabled: {
            if (!root.transcript || !root.visible)
                return false
            const focus = root.Window.activeFocusItem
            return !(focus && focus.cursorPosition !== undefined && focus.length !== undefined
                     && focus.cursorPosition < focus.length)
        }
        onActivated: root.jumpToLatest()
    }

    // Pins the bottom once. Heights that arrive later need nothing more: every
    // geometry, header and footer change makes TranscriptView hold the tail.
    function settleTranscriptTail() {
        if (!transcript || !transcript.followTail || transcript.wheelEngaged
                || (transcriptScrollBar && transcriptScrollBar.pressed))
            return
        restoringTranscript = true
        transcript.holdReadingPosition()
        restoringTranscript = false
    }

    function transcriptInputActive() {
        return !!transcript && (transcript.scrolling || transcriptWheelEventPending
                                || transcript.wheelEngaged
                                || (transcriptScrollBar && transcriptScrollBar.pressed))
    }

    // Layout-driven settle point. The C++ TranscriptPolish item invokes this
    // from updatePolish(), i.e. after ListView has committed delegate heights
    // for the frame and before scene sync. Every height/origin/y change of a
    // row requests it, so restoration follows layout rather than a frame count.
    function settleTranscriptLayout() {
        // Row heights reported since the last frame are placed before this one.
        if (transcript)
            transcript.flushRowHeights()
        if (!transcript || restoringTranscript || updatingTranscript)
            return
        restoreTranscriptPosition()
    }

    function beginTranscriptInput() {
        ++transcriptInputRevision
        if (transcript)
            transcript.clearHistoryTrimBlocks()
    }

    function followTranscriptInputMotion(delta) {
        // Credit the physical motion to the anchor, then re-select the interior
        // row for the new viewport.
        if (transcriptAnchor && !transcript.followTail
                && transcriptWheel.direction !== 0)
            transcriptAnchor = Object.assign({}, transcriptAnchor,
                                             {offset: transcriptAnchor.offset + delta, text: undefined})
        captureTranscriptWheelPosition()
    }

    function captureTranscriptPosition() {
        return TranscriptPosition.capture(transcript)
    }

    function captureTranscriptWheelPosition() {
        transcriptAnchor = captureTranscriptPosition()
        return transcriptAnchor
    }

    function restoreTranscriptPosition() {
        restoreTranscriptPositionInternal(false)
    }

    function restoreTranscriptPositionInternal(preserveDuringInput) {
        restoreCapturedTranscriptPosition(transcriptAnchor, preserveDuringInput)
    }

    function restoreCapturedTranscriptPosition(anchor, preserveDuringInput) {
        traceTranscript("restore-request")
        if (!transcript || !transcriptWheel || !transcriptScrollBar || restoringTranscript
                || updatingTranscript || (!preserveDuringInput && (transcript.scrolling
                || transcript.wheelEngaged || transcriptScrollBar.pressed))) return
        restoringTranscript = true
        transcript.forceLayout()
        if (transcript.followTail) {
            transcript.positionViewAtEnd()
            settleTranscriptTail()
        } else if (anchor && messages.count > 0) {
            // Rows sit at exact positions, so restoring is adopting the anchor as
            // the view's reading position; no row has to be materialized first.
            transcript.holdAnchor(anchor)
            traceTranscript("restore-applied", {})
        }
        restoringTranscript = false
    }

    function setSessionMessageModel(model, scope, changed) {
        const activated = transcriptHost.activate(scope || "", model)
        transcriptScope = scope || ""
        transcriptAnchor = transcriptPositions[transcriptScope] || null
        // Models are cached per conversation even though the expensive QML
        // viewport is shared. A clean cached model can restore immediately;
        // hiding the viewport for a settle cycle causes a visible flash on
        // every A -> B -> A switch and is unnecessary when rows did not change.
        if (!changed) {
            settlingTranscript = false
            transcript.followTail = transcriptAnchor ? transcriptAnchor.followTail : true
            restoreTranscriptPosition()
            transcriptAnchor = captureTranscriptPosition()
            return
        }
        settlingTranscript = true
        transcriptSettleStarted = Date.now()
        traceTranscript("settle-begin", {scope: transcriptScope})
        transcriptSettleTimer.restart()
        restoringTranscript = true
        transcriptWheel.enabled = false
        transcriptWheel.direction = 0
        transcript.cancelFlick()
        transcript.followTail = transcriptAnchor ? transcriptAnchor.followTail : true
        transcriptWheel.enabled = true
        restoringTranscript = false
        restoreTranscriptPosition()
        Qt.callLater(root.restoreTranscriptPosition)
    }

    function captureSessionTranscriptPosition() {
        if (transcriptScope && messages.count > 0 && !settlingTranscript)
            transcriptPositions[transcriptScope] = captureTranscriptPosition()
    }

    function beginSessionMessageUpdate() {
        beginTranscriptUpdate()
    }

    function endSessionMessageUpdate() {
        endTranscriptUpdate()
    }

    function releaseSessionTranscript(scope) {
        // Evicted transcripts restart at the tail; do not keep their anchors forever.
        delete transcriptPositions[scope || ""]
        transcriptHost.release(scope || "")
    }

    function warmTranscriptCount() {
        return transcriptHost.cachedTranscripts.length
    }

    function prepareStreamingViewport(item) {
        if (!transcript || !agentHost.sessionRunning || !item || item.kind === "user"
                || transcript.streamingViewportPrepared)
            return
        transcript.streamingViewportPrepared = true
        // Streaming is not a change in reading intent: keep following when
        // already at the bottom, and preserve history reading otherwise.
        transcript.streamingTailRequested = transcript.followTail
    }

    function appendSessionMessage(item) {
        prepareStreamingViewport(item)
        beginTranscriptUpdate()
        messages.append(item)
        endTranscriptUpdate()
    }

    function beginTranscriptUpdate() {
        // A wheel/scrollbar gesture in flight keeps its own row anchor, which
        // tracks physical motion exactly. Otherwise the reading row is captured
        // before the mutation; TranscriptView holds it through the heights that
        // arrive afterwards.
        const gestureOwnsPosition = !settlingTranscript && !restoringTranscript && transcript
            && !transcript.followTail
            && transcriptWheel.direction !== 0 && transcriptInputActive()
        // The view's own reading anchor is current: it is renewed after every
        // move the reader makes and every hold the view makes. Capturing from
        // the screen instead lays out the rows' documents first, so a diagram
        // that finished loading moves the reader's text before the view could
        // hold it, and the capture would adopt the moved position.
        if (!gestureOwnsPosition && !settlingTranscript && !restoringTranscript)
            transcriptAnchor = transcript && !transcript.followTail && transcript.readingAnchor
                ? transcript.readingAnchor : captureTranscriptPosition()
        updatingTranscript = true
    }

    function endTranscriptUpdate() {
        updatingTranscript = false
        // Height notifications during the mutation are deliberately ignored.
        // Always schedule a tail settle, including when immediate restoration
        // is deferred by ListView's residual movement state.
        if (transcript.followTail)
            settleTranscriptTail()
        if (!transcript.followTail
                && transcriptWheel.direction !== 0 && transcriptInputActive()) {
            // Gesture-owned update (see beginTranscriptUpdate).
            agentHost.scheduleTranscriptRestore()
            return
        }
        const updateAnchor = transcriptAnchor
        const revision = ++transcriptUpdateRevision
        const inputRevision = transcriptInputRevision
        const inputWasActive = transcriptInputActive()
        // ListView may revise estimates for recycled delegates after a model
        // update. Restore the captured reading row even during an active
        // flick so those estimate changes cannot move content under the
        // pointer. This does not re-enable tail following or pagination.
        restoreCapturedTranscriptPosition(updateAnchor, inputWasActive)
        // Late delegate materialization is handled by the layout-driven settle
        // (row y / contentHeight change -> polish -> settleTranscriptLayout).
        Qt.callLater(function() {
            if (revision === root.transcriptUpdateRevision
                    && inputRevision === root.transcriptInputRevision)
                root.restoreCapturedTranscriptPosition(updateAnchor, inputWasActive)
        })
    }

    // History pages (older prepends, newer edge-window replacements) can land
    // while a kinetic flick is running. Restoring the reading row would pin it
    // against the flick; TranscriptView instead absorbs the known height
    // shift of a page as it happens, so a kinetic page update only records the
    // reading position and leaves contentY to the flick.
    property bool transcriptPageKinetic: false

    function beginTranscriptPageUpdate() {
        transcriptPageKinetic = !!transcript && transcript.flicking && !transcript.dragging
            && !transcript.followTail && !settlingTranscript && !restoringTranscript
        traceTranscript("page-update-begin", {kinetic: transcriptPageKinetic})
        if (!transcriptPageKinetic) {
            beginTranscriptUpdate()
            return
        }
        transcriptAnchor = captureTranscriptPosition()
        updatingTranscript = true
    }

    function endTranscriptPageUpdate() {
        if (!transcriptPageKinetic) {
            endTranscriptUpdate()
            return
        }
        transcriptPageKinetic = false
        updatingTranscript = false
        // Delegates materialized by the page publish heights in later polish
        // passes; settleTranscriptLayout places them.
        agentHost.scheduleTranscriptRestore()
    }

    function prependSessionMessages(items) {
        beginTranscriptPageUpdate()
        messages.prepend(items)
        endTranscriptPageUpdate()
    }

    function updateSessionMessage(index, item) {
        traceTranscript("delta", {messageIndex: index, characters: (item.body || "").length})
        prepareStreamingViewport(item)
        beginTranscriptUpdate()
        // Session updates address canonical messages; collapsed activities and
        // split Markdown blocks make the displayed row count a different size.
        if (index >= 0 && index < messages.sourceCount())
            messages.set(index, item)
        endTranscriptUpdate()
    }

    function updateSessionMessages(updates) {
        for (const update of updates)
            prepareStreamingViewport(update.message)
        beginTranscriptUpdate()
        for (const update of updates) {
            traceTranscript("delta", {messageIndex: update.index, characters: (update.message.body || "").length})
            if (update.index >= 0 && update.index < messages.sourceCount())
                messages.set(update.index, update.message)
        }
        endTranscriptUpdate()
    }

    function debugMessageSurfaceWidth(index) {
        const delegate = transcript.itemAtIndex(index)
        if (!delegate)
            return -1
        for (let child of delegate.children)
            if (child.objectName === "messageSurface")
                return child.width
        return -1
    }

    function debugMessageBodySelectable(index) {
        const delegate = transcript.itemAtIndex(index)
        if (!delegate)
            return false
        const stack = delegate.children.slice()
        while (stack.length > 0) {
            const item = stack.pop()
            if (item.objectName === "messageBody")
                return item.selectByMouse === true
            for (let child of item.children || [])
                stack.push(child)
        }
        return false
    }

    function prepareBenchmarkMessages(count) {
        transcript.followTail = false
        messages.clear()
        for (let index = 0; index < count; ++index) {
            if (index % 9 === 4) {
                appendMessage("tool", "Reading and analyzing source files", "Tool call · " + index, "")
            } else if (index % 11 === 7) {
                appendMessage("file", "EditorWidget.cpp", "src/editor/EditorWidget.cpp", "src/editor/EditorWidget.cpp")
            } else if (index % 3 === 0) {
                appendMessage("user", "Benchmark message " + index + ": inspect the active worktree.", "You", "")
            } else {
                appendMessage("assistant",
                              "The agent transcript stays virtualized while this response contains enough text to exercise wrapping and GPU-backed scrolling.",
                              "FaifoCode Agent", "")
            }
        }
        transcript.positionViewAtBeginning()
    }

    function setBenchmarkScrollProgress(progress) {
        // Programmatic navigation supersedes wheel anchoring and any pending
        // mutation correction.
        beginTranscriptInput()
        if (transcriptWheel)
            transcriptWheel.direction = 0
        transcript.followTail = progress >= 1
        transcript.streamingTailRequested = transcript.followTail
        const maximum = Math.max(0, transcript.contentHeight - transcript.height)
        // Move as navigation, not as layout displacement: adopt the new
        // reading position as the anchor so it is not restored away.
        restoringTranscript = true
        transcript.contentY = maximum * Math.max(0, Math.min(1, progress))
        restoringTranscript = false
        transcript.previousScrollY = transcript.contentY
        captureTranscriptWheelPosition()
    }

    // The failed turn Retry sends again: the latest turn, when it failed and the conversation
    // is idle, with the prompt that opened it. Steers belong to that turn and are not its
    // prompt. A prompt with images or from another agent is not resent, since Retry could not
    // send it as it was, and neither while the composer holds attachments, which a send would
    // carry along, nor while older history is shown instead of the latest turn.
    function findRetryableFailure() {
        const model = agentHost.messageModel
        if (!model || agentHost.sessionRunning || !agentHost.agentAvailable || agentHost.attachments.length > 0 || agentHost.historyState.hasNewer)
            return null
        let errorKey = ""
        for (let i = model.sourceCount() - 1; i >= 0; --i) {
            const row = model.source(i)
            // A turn that ended other than failed needs no retry, whatever errors it showed.
            if (row.subtype === "turnEnd" && row.status !== "failed")
                return null
            // The daemon owns task wakes and their retries, except a wake whose turn could not
            // start: Retry hands its result to the agent as a new turn.
            if (row.eventType === "background_task.wake") {
                const result = String(row.body || row.title || "").trim()
                return errorKey.length > 0 && result.length > 0
                    ? {key: errorKey, prompt: "Continue with this background task result:\n" + result} : null
            }
            if (row.kind === "error") {
                if (errorKey.length === 0)
                    errorKey = String(row.messageKey || "")
                continue
            }
            if (row.kind !== "user" || row.eventType === "turn.steered")
                continue
            const text = String(row.body || "").trim()
            const resendable = text.length > 0 && (row.images || []).length === 0 && row.subtype !== "agentMessage"
            return errorKey.length > 0 && resendable ? {key: errorKey, prompt: text} : null
        }
        return null
    }
    // The source's revision also follows row updates that keep the count.
    readonly property var retryableFailure: {
        if (agentHost.messageModel)
            agentHost.messageModel.sourceRevision
        return findRetryableFailure()
    }
    // Checked again when clicked: the shown banner may be a moment out of date.
    function retryFailedTurn(key) {
        const failure = findRetryableFailure()
        if (!failure || failure.key !== key)
            return
        agentHost.submitConfiguredPrompt(failure.prompt, {model: selectedModel, effort: selectedEffort, permission: permission, provider: selectedProvider})
        revealLatestAfterSubmit()
    }

    function syncScheduleContext() {
        const bridge = agentHost.scheduleBridge
        if (!bridge)
            return
        const count = agentHost.messageModel ? agentHost.messageModel.count : 0
        let sessionId = ""
        for (const conversation of agentHost.conversations || []) {
            if (conversation.active)
                sessionId = conversation.sessionId || conversation.id || ""
        }
        bridge.setContext(count === 0, sessionId, agentHost.activePath || "", selectedProvider,
                          selectedModel, selectedEffort)
    }
    Component.onCompleted: syncScheduleContext()
    onSelectedProviderChanged: {
        choosingAgent = false
        pickedAgent = ""
        syncScheduleContext()
    }
    onSelectedModelChanged: syncScheduleContext()
    onSelectedEffortChanged: syncScheduleContext()
    Connections {
        target: agentHost
        function onConversationsChanged() { root.syncScheduleContext() }
        function onActivePathChanged() { root.syncScheduleContext() }
        function onMessageModelChanged() { root.syncScheduleContext() }
        function onScheduleBridgeChanged() { root.syncScheduleContext() }
    }
    Connections {
        target: agentHost.messageModel
        function onCountChanged() { root.syncScheduleContext() }
    }

    function submitCurrentPrompt() {
        if (!agentHost.agentAvailable || agentHost.steeringPending || agentHost.imageSend.active || root.copilotUnavailable || agentHost.unsentTurn.id)
            return
        const bridge = agentHost.scheduleBridge
        if (bridge && bridge.scheduleSet && bridge.newConversation && !agentHost.sessionRunning) {
            bridge.draftPrompt = prompt.text
            if (bridge.send())
                return
        }
        const value = prompt.text.trim()
        if (value.length === 0 && agentHost.attachments.length === 0)
            return
        if (agentHost.sessionRunning) {
            agentHost.steerPrompt(value)
            revealLatestAfterSubmit()
            return
        }
        const slashCommand = root.slashCommandForText(value)
        if (slashCommand && slashCommand.id === "plan" && value.length > slashCommand.label.length) {
            const planPrompt = value.substring(slashCommand.label.length).trim()
            if (planPrompt.length === 0)
                return
            agentHost.submitConfiguredPrompt(planPrompt, {model: selectedModel, effort: selectedEffort, permission: permission, provider: selectedProvider, mode: "plan", draft: value})
            if (agentHost.sessionRunning) {
                prompt.clear()
                revealLatestAfterSubmit()
            }
            return
        }
        if (value.startsWith("/") && root.visibleSlashCommands.length > 0) {
            root.applySlashCommand(root.visibleSlashCommands[0])
            return
        }
        if (root.retiredNotice !== "") {
            workspaceToast.show("Choose another agent first. Your message is kept.")
            return
        }
        if (root.providerBlocked) {
            // The draft stays in the composer and sends once the provider is set up.
            root.heldMessage = {provider: root.selectedProvider, scope: root.draftScope, text: prompt.text}
            root.showProviderSetup()
            workspaceToast.show("Set up " + root.providerTitle(root.selectedProvider) + " first. Your message is kept.")
            return
        }
        agentHost.submitConfiguredPrompt(value, {model: selectedModel, effort: selectedEffort, permission: permission, provider: selectedProvider})
        if (agentHost.sessionRunning) {
            prompt.clear()
            revealLatestAfterSubmit()
        }
    }

    // Sending is a change of reading intent: the reader wants to see the
    // message they sent and its answer, not the history they scrolled to.
    function revealLatestAfterSubmit() {
        if (!transcript || transcript.followTail)
            return
        traceTranscript("submit-reveal-latest", {})
        jumpToLatest()
    }

    readonly property var messages: agentHost.messageModel

    Rectangle {
        anchors.fill: parent
        color: FaifoTheme.t.pageBg
    }

    Basic.SplitView {
        id: workspaceSplit
        objectName: "agentWorkspaceSplit"
        anchors.fill: parent
        orientation: Qt.Horizontal
        // A drag sets the sidebar's preferred width; keep it in unscaled pixels so a
        // zoom change rescales the user's choice instead of restoring the default.
        onResizingChanged: {
            if (!resizing && sidebar.visible)
                sidebar.unscaledWidth = Math.max(188, Math.min(320, sidebar.width / FaifoTheme.zoom));
        }
        handle: Item {
            id: sidebarHandle
            objectName: "sidebarResizeHandle"
            // One pixel of layout, as the mock's divider; the grab area is wider.
            implicitWidth: agentHost.productSidebarVisible && !agentHost.compactMode && !agentHost.transcriptOnly ? 1 : 0
            containmentMask: Item {
                objectName: "sidebarResizeGrabArea"
                width: sidebarHandle.implicitWidth > 0 ? FaifoTheme.px(6, FaifoTheme.zoom) : 0
                height: sidebarHandle.height
                x: (sidebarHandle.width - width) / 2
            }
            readonly property color dividerColor: SplitHandle.pressed ? FaifoTheme.t.accent
                                                 : SplitHandle.hovered ? FaifoTheme.t.borderStrong : FaifoTheme.t.panelBorder
            Rectangle {
                objectName: "sidebarDivider"
                visible: parent.implicitWidth > 0
                anchors.horizontalCenter: parent.horizontalCenter
                height: parent.height
                width: 1
                color: parent.dividerColor
            }
            HoverHandler {
                enabled: parent.implicitWidth > 0
                cursorShape: Qt.SplitHCursor
            }
        }

        AgentSidebar {
            id: sidebar
            workspace: root
            visible: agentHost.productSidebarVisible && !agentHost.compactMode && !agentHost.transcriptOnly
            // Recipe widths follow interface zoom, as the mock's 240 px sidebar does.
            property real unscaledWidth: 240
            function applyWidth() {
                SplitView.preferredWidth = FaifoTheme.px(unscaledWidth, FaifoTheme.zoom);
            }
            SplitView.minimumWidth: visible ? FaifoTheme.px(188, FaifoTheme.zoom) : 0
            SplitView.maximumWidth: visible ? FaifoTheme.px(320, FaifoTheme.zoom) : 0
            Component.onCompleted: applyWidth()
            onUnscaledWidthChanged: applyWidth()
            Connections {
                target: FaifoTheme
                function onZoomChanged() { sidebar.applyWidth(); }
            }
        }

        Rectangle {
            id: chatPane
            objectName: "chatPane"
            SplitView.fillWidth: true
            // The Editor and Git views narrow the conversation to 240 at the least.
            SplitView.minimumWidth: FaifoTheme.px(240, FaifoTheme.zoom)
            color: FaifoTheme.t.pageBg

            ColumnLayout {
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.horizontalCenter: parent.horizontalCenter
                width: parent.width
                spacing: 0

                AgentWorkspaceHeader {
                    id: workspaceHeader
                    workspace: root
                    // faifocode#598: a remote conversation's host shows its own title bar. In the
                    // Editor and Git views the shell's header bar spans the window instead.
                    visible: !agentHost.transcriptOnly && agentHost.conversationView === "chat"
                    Layout.fillWidth: true
                    Layout.preferredHeight: implicitHeight
                }

                AgentScopeNotice {
                    workspace: root
                    visible: shown && !agentHost.transcriptOnly
                }

                WarmTranscriptHost {
                    id: transcriptHost
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    // Keep the final row clear of the composer even while
                    // the viewport is pinned during streaming or a new send.
                    Layout.bottomMargin: FaifoTheme.px(20, FaifoTheme.zoom)
                    initialModel: agentHost.messageModel
                    transcriptFactory: cachedTranscriptFactory
                    onTranscriptActivated: function(view) {
                        root.transcript = view
                        root.transcriptWheel = view.wheelController
                        root.transcriptScrollBar = view.verticalScrollBar
                    }

                    Rectangle {
                        id: transcriptFindBar
                        objectName: "transcriptFindBar"
                        readonly property var view: root.transcript
                        visible: !!view && view.findOpen
                        z: 10
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.topMargin: FaifoTheme.px(8, FaifoTheme.zoom)
                        anchors.rightMargin: FaifoTheme.px(16, FaifoTheme.zoom)
                        width: Math.min(parent.width - FaifoTheme.px(32, FaifoTheme.zoom), FaifoTheme.px(380, FaifoTheme.zoom))
                        height: findRow.height + (findStatusText.visible ? findStatusText.height + FaifoTheme.px(4, FaifoTheme.zoom) : 0) + FaifoTheme.px(8, FaifoTheme.zoom)
                        radius: FaifoTheme.px(7, FaifoTheme.zoom)
                        color: FaifoTheme.t.surfaceRaised
                        border.color: FaifoTheme.t.borderStrong
                        Accessible.role: Accessible.ToolBar
                        Accessible.name: "Find in conversation"
                        Connections {
                            target: transcriptFindBar.view
                            ignoreUnknownSignals: true
                            function onFindOpened() {
                                findField.forceActiveFocus()
                                findField.selectAll()
                            }
                        }
                        Row {
                            id: findRow
                            x: FaifoTheme.px(6, FaifoTheme.zoom)
                            y: FaifoTheme.px(4, FaifoTheme.zoom)
                            width: parent.width - FaifoTheme.px(12, FaifoTheme.zoom)
                            height: FaifoTheme.px(30, FaifoTheme.zoom)
                            spacing: FaifoTheme.px(4, FaifoTheme.zoom)
                            Basic.TextField {
                                id: findField
                                objectName: "transcriptFindField"
                                width: parent.width - findCount.width - 3 * FaifoTheme.px(28, FaifoTheme.zoom) - 3 * parent.spacing
                                height: FaifoTheme.px(30, FaifoTheme.zoom)
                                placeholderText: "Find in conversation"
                                color: FaifoTheme.t.textMain
                                placeholderTextColor: FaifoTheme.t.textMuted
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: FaifoTheme.buttonRecipe(FaifoTheme.dark, FaifoTheme.zoom, FaifoTheme.ButtonVariant.Secondary, FaifoTheme.ControlSize.Medium, false, false, true, false).fontPixels
                                background: Rectangle {
                                    color: "transparent"
                                }
                                Accessible.name: "Find in conversation"
                                onTextEdited: if (transcriptFindBar.view) transcriptFindBar.view.setFindQuery(text)
                                Keys.onReturnPressed: event => (event.modifiers & Qt.ShiftModifier) ? transcriptFindBar.view.findPrevious() : transcriptFindBar.view.findNext()
                                Keys.onEnterPressed: event => (event.modifiers & Qt.ShiftModifier) ? transcriptFindBar.view.findPrevious() : transcriptFindBar.view.findNext()
                                Keys.onEscapePressed: transcriptFindBar.view.closeFind()
                            }
                            Text {
                                id: findCount
                                objectName: "transcriptFindCount"
                                anchors.verticalCenter: parent.verticalCenter
                                text: transcriptFindBar.view ? transcriptFindBar.view.findCountText : ""
                                color: FaifoTheme.t.textMuted
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                                Accessible.name: text
                            }
                            Basic.ToolButton {
                                objectName: "transcriptFindPrevious"
                                width: FaifoTheme.px(28, FaifoTheme.zoom)
                                height: FaifoTheme.px(28, FaifoTheme.zoom)
                                padding: FaifoTheme.px(7, FaifoTheme.zoom)
                                contentItem: Item {
                                    implicitWidth: FaifoTheme.px(16, FaifoTheme.zoom)
                                    implicitHeight: implicitWidth
                                    FaifoIcon {
                                        anchors.centerIn: parent
                                        box: Math.min(parent.width, parent.height)
                                        name: FaifoTheme.iconForLucide("arrow-up"); color: FaifoTheme.t.textMain
                                    }
                                }
                                background: Rectangle { color: parent.hovered ? FaifoTheme.t.surfaceHover : "transparent"; radius: FaifoTheme.px(4, FaifoTheme.zoom) }
                                onClicked: transcriptFindBar.view.findPrevious()
                                Accessible.name: "Previous match"
                            }
                            Basic.ToolButton {
                                objectName: "transcriptFindNext"
                                width: FaifoTheme.px(28, FaifoTheme.zoom)
                                height: FaifoTheme.px(28, FaifoTheme.zoom)
                                padding: FaifoTheme.px(7, FaifoTheme.zoom)
                                contentItem: Item {
                                    implicitWidth: FaifoTheme.px(16, FaifoTheme.zoom)
                                    implicitHeight: implicitWidth
                                    FaifoIcon {
                                        anchors.centerIn: parent
                                        box: Math.min(parent.width, parent.height)
                                        name: FaifoTheme.iconForLucide("arrow-up"); color: FaifoTheme.t.textMain; rotation: 180
                                    }
                                }
                                background: Rectangle { color: parent.hovered ? FaifoTheme.t.surfaceHover : "transparent"; radius: FaifoTheme.px(4, FaifoTheme.zoom) }
                                onClicked: transcriptFindBar.view.findNext()
                                Accessible.name: "Next match"
                            }
                            Basic.ToolButton {
                                objectName: "transcriptFindClose"
                                width: FaifoTheme.px(28, FaifoTheme.zoom)
                                height: FaifoTheme.px(28, FaifoTheme.zoom)
                                padding: FaifoTheme.px(7, FaifoTheme.zoom)
                                contentItem: Item {
                                    implicitWidth: FaifoTheme.px(16, FaifoTheme.zoom)
                                    implicitHeight: implicitWidth
                                    FaifoIcon {
                                        anchors.centerIn: parent
                                        box: Math.min(parent.width, parent.height)
                                        name: FaifoTheme.iconForLucide("plus"); color: FaifoTheme.t.textMain; rotation: 45
                                    }
                                }
                                background: Rectangle { color: parent.hovered ? FaifoTheme.t.surfaceHover : "transparent"; radius: FaifoTheme.px(4, FaifoTheme.zoom) }
                                onClicked: transcriptFindBar.view.closeFind()
                                Accessible.name: "Close find"
                            }
                        }
                        Text {
                            id: findStatusText
                            objectName: "transcriptFindStatus"
                            x: FaifoTheme.px(12, FaifoTheme.zoom)
                            y: findRow.y + findRow.height + FaifoTheme.px(2, FaifoTheme.zoom)
                            width: parent.width - FaifoTheme.px(24, FaifoTheme.zoom)
                            visible: text.length > 0
                            text: transcriptFindBar.view ? transcriptFindBar.view.findStatus : ""
                            color: FaifoTheme.t.textMuted
                            font.family: FaifoTheme.fontFamily
                            font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                            elide: Text.ElideRight
                        }
                    }

                    Component {
                        id: cachedTranscriptFactory

                        TranscriptView {
                            shell: root
                            host: agentHost
                            preview: imagePreview
                            settleTimer: transcriptSettleTimer
                        }
                    }
                }

                BackgroundTaskBar {
                    workspace: root
                    visible: tasks.length > 0 && !agentHost.transcriptOnly
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(parent.width - FaifoTheme.px(40, FaifoTheme.zoom), root.conversationColumnWidth)
                    Layout.preferredHeight: implicitHeight
                    Layout.bottomMargin: visible ? FaifoTheme.px(6, FaifoTheme.zoom) : 0
                }

                Kit.FaifoBanner {
                    objectName: "composerRetiredProvider"
                    visible: root.retiredNotice !== "" && !agentHost.transcriptOnly
                    title: root.providerTitle(root.selectedProvider) + " is retired"
                    message: root.retiredNotice
                    tone: Kit.FaifoTheme.BannerTone.Warning
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(parent.width - FaifoTheme.px(40, FaifoTheme.zoom), root.conversationColumnWidth)
                    Layout.bottomMargin: visible ? FaifoTheme.px(8, FaifoTheme.zoom) : 0
                }

                Loader {
                    objectName: "composerProviderSetup"
                    active: root.providerSetupShown && !root.installShown && !agentHost.transcriptOnly
                    visible: active
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(parent.width - FaifoTheme.px(40, FaifoTheme.zoom), root.conversationColumnWidth)
                    Layout.preferredHeight: active && item ? item.implicitHeight : 0
                    Layout.bottomMargin: active ? FaifoTheme.px(8, FaifoTheme.zoom) : 0
                    sourceComponent: AgentProviderSetupCard {
                        shell: root
                        setup: root.providerSetup
                        canHide: true
                        onHideRequested: {
                            const hidden = Object.assign({}, root.hiddenSetups)
                            hidden[root.selectedProvider] = true
                            root.hiddenSetups = hidden
                            workspaceToast.show("Setup steps hidden. Open them again from the model button below, or Settings › Providers.")
                        }
                    }
                }

                Loader {
                    objectName: "composerAgentInstall"
                    active: root.installShown && !agentHost.transcriptOnly
                    visible: active
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(parent.width - FaifoTheme.px(40, FaifoTheme.zoom), root.conversationColumnWidth)
                    Layout.preferredHeight: active && item ? item.fittedHeight : 0
                    Layout.bottomMargin: active ? FaifoTheme.px(8, FaifoTheme.zoom) : 0
                    sourceComponent: AgentInstallCard {
                        shell: root
                        install: root.installCard || ({})
                        // The composer and the row under it stay whole on a short window.
                        maximumHeight: Math.max(FaifoTheme.px(200, FaifoTheme.zoom),
                                                root.height - FaifoTheme.px(280, FaifoTheme.zoom))
                        onHideRequested: root.hideInstallCard()
                    }
                }

                RowLayout {
                    visible: !!agentHost.unsentTurn.id && !agentHost.transcriptOnly
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(parent.width - FaifoTheme.px(40, FaifoTheme.zoom), root.conversationColumnWidth)

                    Kit.FaifoBanner {
                        objectName: "unsentMessageBanner"
                        Layout.fillWidth: true
                        tone: Kit.FaifoTheme.BannerTone.Warning
                        title: agentHost.unsentTurn.retrying ? qsTr("Retrying message…") : qsTr("Unsent message")
                        message: (agentHost.unsentTurn.error || "") + "\n" +
                                 String(agentHost.unsentTurn.text || "").slice(0, 160)
                        actionText: agentHost.agentAvailable && !agentHost.sessionRunning &&
                                    !agentHost.unsentTurn.retrying ? qsTr("Retry message") : ""
                        onActionTriggered: agentHost.actOnUnsentTurn(agentHost.unsentTurn.id, true)
                    }
                    Kit.FaifoButton {
                        objectName: "discardUnsentMessage"
                        variant: Kit.FaifoTheme.ButtonVariant.Ghost
                        text: qsTr("Discard unsent message")
                        enabled: !agentHost.sessionRunning && !agentHost.unsentTurn.retrying
                        onClicked: agentHost.actOnUnsentTurn(agentHost.unsentTurn.id, false)
                    }
                }

                AgentPlanningActions {
                    member: workspaceHeader.teamRole || ({})
                    visible: available && !agentHost.transcriptOnly
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(parent.width - FaifoTheme.px(40, FaifoTheme.zoom), root.conversationColumnWidth)
                    Layout.preferredHeight: implicitHeight
                    Layout.bottomMargin: visible ? FaifoTheme.px(8, FaifoTheme.zoom) : 0
                }

                AgentGatheringNotice {
                    member: workspaceHeader.teamRole || ({})
                    visible: available && !agentHost.sessionRunning && !agentHost.transcriptOnly
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(parent.width - FaifoTheme.px(40, FaifoTheme.zoom), root.conversationColumnWidth)
                    Layout.preferredHeight: implicitHeight
                    Layout.bottomMargin: visible ? FaifoTheme.px(8, FaifoTheme.zoom) : 0
                }

                AgentComposer {
                    id: composerArea
                    objectName: "agentBottomComposer"
                    workspace: root
                    // faifocode#598: a remote conversation keeps the machine view's own composer.
                    visible: !agentHost.transcriptOnly
                    modelPopup: root.modelPicker
                    imagePreview: root.imageViewer
                    usageLimitsPopover: root.limitsPopover
                }
            }

        }
    }
}
