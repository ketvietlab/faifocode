// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import "../schedules/ScheduleRules.js" as Rules

// The composer as FaifoCode desktop lays it out: the card holds only the message and its
// send/stop circle; the row below holds attachments, the mode and the branch the agent works
// on at the left, then the model with its effort and the Context & limits ring on the right. The model button opens
// Model & context; the ring opens its panel in place.
Item {
    id: bar
    objectName: "composerBar"

    required property var window
    property var scheduleDrafts: ({})
    readonly property string conversationNumber: window.conversation.number
    readonly property var existingSchedule: window.scheduleStore.clockFor(conversationNumber) || null
    readonly property bool newConversation: window.conversation.transcript === "welcome" && !existingSchedule
    readonly property var scheduleDraft: scheduleDrafts[conversationNumber] || null
    readonly property bool scheduleSet: newConversation && !!scheduleDraft
    function setScheduleDraft(plan) {
        const next = Object.assign({}, scheduleDrafts)
        if (plan) next[conversationNumber] = Object.assign({}, plan)
        else delete next[conversationNumber]
        scheduleDrafts = next
    }
    function submitSchedule(text) {
        if (!scheduleSet || !text.trim()) return false
        const id = window.scheduleStore.save(Object.assign({}, scheduleDraft, {
            name: text.split("\n")[0].slice(0, 64), prompt: text, target: scheduleDraft.newConversation ? 1 : 0,
            conversation: conversationNumber, sourceConversation: conversationNumber,
            provider: provider, model: model, effort: effort, repository: window.repository,
            worktree: !!scheduleDraft.newConversation, creator: "You"
        }))
        if (!id) return false
        setScheduleDraft(null); composer.text = ""; window.openSchedules(id); return true
    }
    function openSchedule() {
        if (newConversation) { firstSchedule.prepare(scheduleDraft); firstSchedule.openAbove(scheduleButton) }
        else if (existingSchedule) existingMenu.popup(scheduleButton, scheduleButton.width - existingMenu.width, -existingMenu.height - px(6))
    }
    // Terminal text attached per conversation (Send to Agent…); the typed text is not touched.
    property var terminalAttachments: ({})
    readonly property var attached: terminalAttachments[conversationNumber] || []
    function setAttached(number, items) { terminalAttachments = Object.assign({}, terminalAttachments, { [number]: items }) }
    function attachTerminalText(number, item) { setAttached(number, (terminalAttachments[number] || []).concat([item])) }
    function setDraft(text) { composer.text = text }
    function previewAttachment(index) { attachmentPreview.show(attached[index]) }
    function closeAttachmentPreview() { attachmentPreview.close() }
    property bool busy: false
    signal stopRequested()
    signal messageSubmitted(string text)
    // The provider cannot start a turn yet: Send keeps the draft and says why.
    property bool blocked: false
    // The provider's setup state (Fixtures.providerSetup), shown on the model button.
    property var setup: null
    property bool compact: false // narrow columns keep only the icons of the mode and the branch
    property string provider: "claude"
    property string model: "Opus 5.5"
    property string placeholder: "Message " + providerLabel + "…"
    property string effort: "Medium"
    property string permission: "Workspace"
    property real contextUsed: 0.16
    readonly property var mode: {
        for (const entry of Fixtures.permissionModes)
            if (entry.label === bar.permission)
                return entry
        return Fixtures.permissionModes[1]
    }
    readonly property string providerLabel: {
        for (const entry of Fixtures.providers)
            if (entry.id === bar.provider)
                return entry.label
        return ""
    }

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    // Review evidence: --open=model|mode|limits; limits-cost opens Cost details and
    // limits-api-key shows a conversation on an API key, which has no such row.
    function openPanel(name) {
        if (["schedule-new", "schedule-repeat", "schedule-ready", "schedule-more", "schedule-weekly", "schedule-at", "schedule-existing"].includes(name)) {
            if (name !== "schedule-existing") composer.text = "Write a new post for the website"
            openSchedule()
            const example = ({ "schedule-repeat": "repeat", "schedule-ready": "repeat", "schedule-weekly": "weekly", "schedule-at": "at", "schedule-more": "more" })[name]
            if (newConversation && example) {
                firstSchedule.preview(example)
                if (name === "schedule-ready") firstSchedule.apply()
            }
        }
        else if (name === "model")
            modelDialog.open()
        else if (name === "mode")
            permissionButton.clicked()
        else if (["limits", "limits-cost", "limits-api-key"].includes(name)) {
            limits.apiKey = name === "limits-api-key"
            limits.toggleAbove(ring)
            limits.costExpanded = name === "limits-cost"
        }
        else if (name === "composer")
            composer.focusInput()
        // The suggestion popovers, for the side by side with the app's composer.
        else if (["mention", "agent-mention", "skill", "slash"].includes(name)) {
            composer.text = ({ "mention": "look at @mai", "agent-mention": "ask @agent/82", "skill": "use $rev", "slash": "/" })[name]
            suggestions.suggestions = ({
                "mention": [{ kind: "file", path: "src/app/main.cpp" }, { kind: "file", path: "src/app/MainWindow.cpp" }, { kind: "file", path: "src/main", directory: true }],
                "agent-mention": [{ kind: "conversation", mention: "@agent/8213", description: "Finish the repository picker", detail: "Claude · cinder-trail" }, { kind: "conversation", mention: "@agent/8215", description: "Follow up on the new UI", detail: "Codex · cinder-trail" }],
                "skill": [{ kind: "skill", mention: "$review", description: "Review the current diff for bugs", detail: "Project skill" }, { kind: "skill", mention: "$release-notes", description: "Draft release notes from merged PRs", detail: "User skill" }],
                "slash": [{ kind: "command", mention: "/compact", description: "Summarize the conversation to free context" }, { kind: "command", mention: "/clear", description: "Start a new conversation" }, { kind: "command", mention: "/model", description: "Choose the model and effort" }]
            })[name]
            composer.focusInput()
        }
    }
    function choosePermission(index) {
        bar.permission = Fixtures.permissionModes[index].label
        permissionMenu.close()
    }

    implicitHeight: composer.y + composer.implicitHeight + footer.anchors.topMargin + footer.height

    // The app draws these inside the card; the kit's composer has no slot for a card there.
    Flow {
        id: attachmentRow
        width: parent.width
        visible: bar.attached.length > 0
        spacing: bar.px(8)
        Repeater {
            model: bar.attached
            TerminalAttachmentCard {
                required property var modelData
                required property int index
                attachment: modelData
                onPreviewRequested: bar.previewAttachment(index)
                onRemoveRequested: bar.setAttached(bar.conversationNumber, bar.attached.filter((_, i) => i !== index))
            }
        }
    }
    TerminalAttachmentPreview { id: attachmentPreview }

    FaifoComposer {
        id: composer
        y: bar.attached.length > 0 ? attachmentRow.implicitHeight + bar.px(8) : 0
        width: parent.width
        busy: bar.busy
        placeholderText: bar.placeholder
        onSubmitted: text => {
            if (bar.scheduleSet) { if (!bar.submitSchedule(text)) composer.text = text; return }
            if (bar.blocked) {
                // FaifoComposer clears its input before it emits submitted; put the draft back.
                composer.text = text
                bar.window.showSetup(bar.provider)
                bar.window.notify("Set up " + bar.providerLabel + " first. Your message is kept.")
                return
            }
            bar.messageSubmitted(text)
            bar.window.notify("Sent to " + bar.providerLabel)
            bar.setAttached(bar.conversationNumber, [])
            composer.text = ""
        }
        onStopRequested: { bar.stopRequested(); bar.window.notify("Stopped the turn") }
    }

    ComposerSuggestions {
        id: suggestions
        anchors.left: composer.left
        anchors.right: composer.right
        anchors.bottom: composer.top
        anchors.bottomMargin: bar.px(6)
        z: 20
    }

    RowLayout {
        id: footer
        anchors.top: composer.bottom
        anchors.topMargin: bar.px(4)
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: bar.px(2)
        anchors.rightMargin: bar.px(2)
        height: bar.px(28)
        spacing: bar.px(2)

        FaifoIconButton {
            id: attach
            controlSize: FaifoTheme.ControlSize.Small
            iconWeight: FaifoTheme.IconWeight.Regular
            glyphSize: composer.recipe.attachIconSize
            iconName: "plus"
            text: "Add images or text files"
            onClicked: attachMenu.popup(attach, 0, -attachMenu.height - bar.px(4))
        }

        ComposerFooterButton {
            id: permissionButton
            iconName: bar.mode.icon
            text: bar.mode.label
            warning: bar.mode.elevated
            showLabel: !bar.compact
            open: permissionMenu.visible
            Accessible.description: "Permissions for the next message. Restricted actions are blocked without approval prompts."
            onClicked: permissionMenu.popup(permissionButton, 0, -permissionMenu.height - bar.px(4))
        }

        // Where the agent works: the branch of the conversation's worktree. A planning
        // conversation and a team's leader have no choice here.
        ComposerFooterButton {
            id: branchButton
            objectName: "composerBranch"
            // Why the branch cannot be chosen; empty where it can.
            readonly property string lock: bar.window.conversation.branchLock
                || (bar.window.conversation.planningContext ? "Planning works on " + text : "")
            readonly property bool locked: lock !== ""
            visible: text !== ""
            iconName: "branch"
            text: bar.window.conversation.worktree || ""
            maximumLabel: bar.px(200)
            showLabel: !bar.compact && bar.width >= bar.px(520)
            showChevron: !locked
            interactive: !locked
            Accessible.role: locked ? Accessible.StaticText : Accessible.Button
            Accessible.name: "Branch " + text
            Accessible.description: lock || bar.window.repository.split("/").pop() + " · " + text
            onClicked: if (!locked) bar.window.picker.open()
        }

        Item { Layout.fillWidth: true }

        ComposerFooterButton {
            id: modelButton
            Layout.maximumWidth: Math.max(bar.px(40), footer.width - attach.width - permissionButton.width - ring.width
                                              - (branchButton.visible ? branchButton.width : 0)
                                              - (scheduleButton.visible ? scheduleButton.width : 0) - bar.px(20))
            text: bar.providerLabel + " · " + bar.model + "   " + bar.effort
            iconName: bar.setup ? "warning" : ""
            warning: !!bar.setup
            open: modelDialog.visible
            Accessible.name: "Choose model and reasoning effort"
            Accessible.description: bar.providerLabel + " · " + bar.model + " · " + bar.effort + " effort"
                                    + (bar.setup ? ". " + bar.setup.title : "")
            onClicked: modelDialog.open()
        }

        FaifoUsageRing {
            id: ring
            objectName: "composerContextRing"
            Layout.alignment: Qt.AlignVCenter
            value: bar.contextUsed
            onClicked: limits.toggleAbove(ring)
        }
        FaifoIconButton {
            id: scheduleButton
            objectName: "composerScheduleClock"
            Layout.alignment: Qt.AlignVCenter
            controlSize: FaifoTheme.ControlSize.Small
            // The clock symbol has optical margins; match its visible circle to the ring.
            glyphSize: ring.recipe.size * 1.24
            visible: bar.newConversation || !!bar.existingSchedule
            iconName: "clock"; checkable: true
            checked: bar.scheduleSet || (!!bar.existingSchedule && bar.existingSchedule.enabled)
            previewState: checked ? ({ hovered: true, pressed: down, enabled: enabled, focused: visualFocus }) : null
            text: bar.newConversation ? (bar.scheduleSet ? "Scheduled · " + Rules.nextLabel(bar.scheduleDraft) : "Schedule first message")
                  : bar.existingSchedule ? (bar.existingSchedule.enabled ? "Next run: " + Rules.nextLabel(bar.existingSchedule) : "Schedule paused") : "Schedule"
            onClicked: {
                checked = Qt.binding(() => bar.scheduleSet || (!!bar.existingSchedule && bar.existingSchedule.enabled))
                bar.openSchedule()
            }
        }
    }

    ConversationSchedulePopover { id: firstSchedule; onConfigured: plan => bar.setScheduleDraft(plan) }
    FaifoMenu {
        id: existingMenu
        FaifoMenuSection { text: bar.existingSchedule ? bar.existingSchedule.name : "Schedule" }
        FaifoMenuItem { text: "Edit"; iconName: "edit"; onTriggered: bar.window.editExistingSchedule(bar.existingSchedule) }
        FaifoMenuItem { text: bar.existingSchedule && bar.existingSchedule.enabled ? "Pause" : "Resume"; onTriggered: if (bar.existingSchedule) bar.window.scheduleStore.patch(bar.existingSchedule.id, { enabled: !bar.existingSchedule.enabled }) }
        FaifoMenuItem { text: "Open in Schedules"; onTriggered: if (bar.existingSchedule) bar.window.openSchedules(bar.existingSchedule.id) }
    }
    function scheduleEvidenceChecks(state) {
        const geometry = scheduleButton.visible && scheduleButton.x >= ring.x + ring.width
            && scheduleButton.x + scheduleButton.width <= footer.width + 1
            && Math.abs(FaifoTheme.iconDrawSize(scheduleButton.glyphSize) * 0.817 - ring.width) < 1
            && Math.abs(scheduleButton.y + scheduleButton.height / 2 - ring.y - ring.height / 2) <= 0.5
        if (newConversation) {
            const valid = geometry && composer.width === width && composer.actionButton.visible
                && (firstSchedule.geometryVisible() || (scheduleSet && scheduleButton.checked))
                && (state !== "schedule-new" || (firstSchedule.sendNowSelected() && !scheduleSet && !scheduleButton.checked))
            if (!valid) console.warn("QML schedule geometry: ring=" + ring.x + "/" + ring.width + " center=" + (ring.y + ring.height / 2) + ", clock=" + scheduleButton.x + "/" + footer.width + " glyph=" + scheduleButton.glyphSize + " center=" + (scheduleButton.y + scheduleButton.height / 2) + ", popup=" + firstSchedule.x + "," + firstSchedule.y + " " + firstSchedule.width + "x" + firstSchedule.height + ", overlay=" + (firstSchedule.parent ? firstSchedule.parent.width + "x" + firstSchedule.parent.height : "none"))
            return valid
        }
        return geometry && !!existingSchedule && existingMenu.visible
    }
    function scheduleChecks() {
        if (!newConversation) return false
        setScheduleDraft(null); openSchedule()
        const defaults = firstSchedule.sendNowSelected() && !scheduleSet && !scheduleButton.checked
        firstSchedule.preview("at"); firstSchedule.close(); openSchedule()
        const cancelDefault = firstSchedule.sendNowSelected() && !scheduleSet && !scheduleButton.checked
        firstSchedule.preview("repeat")
        firstSchedule.apply()
        const scheduled = scheduleSet && composer.actionButton.visible
            && composer.actionButton.Accessible.name === "Send request" && composer.width === width
        scheduleButton.clicked()
        const staysActive = scheduleButton.checked && firstSchedule.visible
            && firstSchedule.mode === 2
        const previous = JSON.stringify(scheduleDraft)
        firstSchedule.preview("at"); firstSchedule.close(); openSchedule()
        const cancelSaved = firstSchedule.mode === 2 && JSON.stringify(scheduleDraft) === previous && scheduleButton.checked
        firstSchedule.close()
        composer.text = "A scheduled first message"
        const count = window.scheduleStore.entries.length
        composer.actionButton.clicked()
        const saved = window.scheduleStore.entries.length === count + 1
            && !!existingSchedule && existingSchedule.prompt === "A scheduled first message"
        return defaults && cancelDefault && scheduled && staysActive && cancelSaved && saved && !!existingSchedule && !newConversation
    }
    FaifoMenu {
        id: attachMenu
        FaifoMenuItem { text: "Attach files…"; iconName: "attachment"; onTriggered: bar.window.notify("Attached design-system.md") }
        FaifoMenuItem { text: "Add a screenshot"; iconName: "image"; onTriggered: bar.window.notify("Added a screenshot") }
        FaifoMenuItem { text: "Mention a conversation"; iconName: "chat"; shortcut: "@"; onTriggered: composer.text += "@agent/" }
    }

    FaifoMenu {
        id: permissionMenu
        width: Math.min(bar.px(340), bar.window.width - bar.px(24))
        FaifoMenuSection { text: "Mode" }
        Repeater {
            model: Fixtures.permissionModes
            FaifoMenuItem {
                required property var modelData
                required property int index
                text: modelData.label
                description: modelData.description
                iconName: modelData.icon
                warning: modelData.elevated
                shortcut: String(index + 1)
                checkable: true
                checked: bar.permission === modelData.label
                onTriggered: bar.choosePermission(index)
                // The highlighted item has focus: 1–3 choose from anywhere in the menu.
                Keys.onPressed: event => {
                    const choice = event.key - Qt.Key_1
                    if (choice >= 0 && choice < Fixtures.permissionModes.length) {
                        bar.choosePermission(choice)
                        event.accepted = true
                    }
                }
            }
        }
    }

    ModelContextDialog {
        id: modelDialog
        parent: Basic.Overlay.overlay
        provider: bar.provider
        model: bar.model
        window: bar.window
        effort: bar.effort
        // The choice changes the conversation, so its setup state and the composer follow it.
        onChosen: (provider, model, effort) => bar.window.chooseModel(provider, model, effort)
    }

    ContextLimitsPopover {
        id: limits
        provider: bar.provider
        contextUsed: bar.contextUsed
        // A used-up limit shows the same quota and reset as its setup guide.
        rows: bar.setup && bar.setup.limits ? bar.setup.limits : null
        onCompactRequested: bar.window.notify("Compacting the conversation")
    }
}
