import QtQuick
import Faifo
import "TeamPlanning.js" as Planning

Item {
    id: panel
    required property var round
    required property string reviewer
    property var mergedPlans: []
    property var runningTasks: []
    property int waitingCount: 0
    signal focusRequested(Item control)
    component PlanningButton: FaifoButton {
        id: planningButton
        onActiveFocusChanged: if (activeFocus && visible) panel.focusRequested(planningButton)
    }

    function runStageAction(action) {
        // Stage buttons are delegates that disappear on transition. Move focus
        // to the persistent heading before replacing the action row.
        stageHeading.forceActiveFocus()
        panel.actionRequested(action)
    }

    function checkFocusedStageAction(action) {
        for (let index = 0; index < roleActions.count; ++index) {
            const button = roleActions.itemAt(index)
            if (!button || button.objectName !== "planningAction-" + action) continue
            button.forceActiveFocus()
            if (!button.activeFocus) return false
            button.clicked()
            return stageHeading.activeFocus
        }
        return false
    }

    signal reopenRequested()
    signal historyRequested(var plan)
    property bool editing: false
    readonly property string stage: round ? round.state : ""
    signal markdownSaved(string markdown)
    signal actionRequested(string action)
    signal leaderRequested()
    signal planRequested()
    signal referenceRequested(string kind)

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    implicitHeight: content.implicitHeight + px(32)
    onRoundChanged: {
        if (!round || !draft || draft.roundKey !== round.path)
            editing = false
    }

    Rectangle {
        anchors.fill: parent
        color: FaifoTheme.t.panelBg
        border.color: FaifoTheme.t.panelBorder
        radius: panel.px(8)
    }
    Column {
        id: content
        x: panel.px(16)
        y: panel.px(16)
        width: panel.width - panel.px(32)
        spacing: panel.px(8)

        FaifoBadge {
            text: panel.round ? "Planning · Round " + panel.round.number : "Active team"
            tone: FaifoTheme.BadgeTone.Info
        }
        Text {
            id: stageHeading
            objectName: "planningStageHeading"
            Accessible.role: Accessible.Heading
            Accessible.name: text
            width: parent.width
            onActiveFocusChanged: if (activeFocus) panel.focusRequested(stageHeading)
            Rectangle {
                anchors.fill: parent
                anchors.margins: -panel.px(2)
                visible: stageHeading.activeFocus
                color: "transparent"
                border.color: FaifoTheme.t.focusBorder
                radius: panel.px(4)
            }
            text: panel.round ? "Planning with the leader" : "Planning history"
            color: FaifoTheme.t.textMain
            font.family: FaifoTheme.fontFamily
            font.pixelSize: panel.px(21)
            font.bold: true
            wrapMode: Text.Wrap
        }
        Text {
            width: parent.width
            visible: !!panel.round
            text: ({
                empty: "Waiting for the first plan. This team is not stalled.",
                draft: "Draft · The leader can send this revision to the owner.",
                owner: "Waiting for owner · Confirm the proposed scope.",
                review: "In review · The reviewer checks the owner's confirmed revision.",
                changes: "Changes requested · The proposed workspace entry needs a keyboard path.",
                approved: "Approved · The owner and reviewer agree on this revision.",
                merging: "Merge pending · Implementation tasks are still on hold.",
                "merge-error": "Merge failed · The PR is still approved. Retry the simulated merge.",
                merged: "Merged into integration · The leader may now publish implementation tasks."
            })[panel.stage] || ""
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: panel.px(13)
            wrapMode: Text.Wrap
        }
        Repeater {
            model: panel.round ? [
                "Plan  " + panel.round.path,
                "Revision  " + (panel.round.revision || "Not drafted"),
                "Planning branch  " + panel.round.branch + " · Separate worktree (simulated)",
                "Plan PR  #" + panel.round.pr + " → integration (fixture)",
                "Reviewer  " + panel.reviewer
            ] : []
            Text {
                required property string modelData
                width: content.width
                text: modelData
                color: FaifoTheme.t.textSecondary
                font.family: FaifoTheme.fontFamily
                font.pixelSize: panel.px(13)
                wrapMode: Text.Wrap
            }
        }
        Text {
            visible: !!panel.round && panel.round.scopeRevision > 0
            width: parent.width
            text: !panel.round ? "" :
                  "Owner scope: revision " + panel.round.scopeRevision
                  + "  ·  Reviewer approval: " + (panel.round.verdictRevision || "Not yet approved")
                  + (panel.round.scopeRevision !== panel.round.revision
                     || (panel.round.verdictRevision > 0 && panel.round.verdictRevision !== panel.round.revision)
                     ? "  ·  Outdated. Confirm and review the new revision." : "")
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: panel.px(13)
            wrapMode: Text.Wrap
        }
        Text {
            visible: !!panel.round && (panel.runningTasks.length > 0 || panel.waitingCount > 0)
            width: parent.width
            text: (panel.runningTasks.length ? panel.runningTasks.join(", ") + " continues within existing scope. " : "")
                  + (panel.waitingCount ? panel.waitingCount + " unstarted task(s) stay waiting. No new assignments." : "")
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: panel.px(13)
            wrapMode: Text.Wrap
        }
        Text {
            visible: !!panel.round && !!panel.round.impactTask
            width: parent.width
            text: !panel.round ? "" : "Potential impact on " + panel.round.impactTask + ": the workspace entry route may change. "
                  + (panel.round.impactRevision === panel.round.revision && !!panel.round.impactChoice
                     ? panel.round.impactChoice === "approve-impact" ? "Owner approved the change for after merge." : "Owner kept existing task scope."
                     : "An owner decision is required before confirming the scope.")
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: panel.px(13)
            wrapMode: Text.Wrap
        }
        FaifoTextArea {
            id: draft
            property string roundKey: ""
            visible: panel.editing
            width: parent.width
            height: panel.px(152)
            Accessible.name: "Plan Markdown source"
        }
        Flow {
            width: parent.width
            spacing: panel.px(8)
            PlanningButton {
                id: editButton
                visible: !!panel.round && !panel.editing && panel.stage !== "merged" && panel.stage !== "merging"
                text: panel.stage === "empty" ? "Leader: draft plan" : "Leader: revise Markdown"
                onClicked: {
                    draft.roundKey = panel.round.path
                    draft.text = panel.round.markdown || Planning.suggestedMarkdown()
                    panel.editing = true
                    draft.focusInput()
                    panel.focusRequested(draft)
                }
            }
            PlanningButton {
                visible: panel.editing
                text: "Save draft revision"
                enabled: !!panel.round && draft.text.trim() !== "" && draft.text !== panel.round.markdown
                onClicked: { panel.markdownSaved(draft.text); panel.editing = false; editButton.forceActiveFocus() }
            }
            PlanningButton { visible: panel.editing; text: "Cancel edit"; onClicked: { panel.editing = false; editButton.forceActiveFocus() } }
            Repeater {
                id: roleActions
                model: panel.editing ? [] : ({
                    draft: [["Leader: send to owner", "submit"]],
                    owner: panel.round && panel.round.impactTask
                        ? [["Owner: keep existing scope", "keep-scope"], ["Owner: approve task change", "approve-impact"], ["Owner: confirm scope", "lock"]]
                        : [["Owner: confirm scope", "lock"]],
                    review: [["Reviewer: approve revision", "pass"], ["Reviewer: request changes", "revise"]],
                    approved: [["Simulate merge", "merge"]],
                    merging: [["Complete simulated merge", "finish"], ["Simulate merge failure", "fail"]],
                    "merge-error": [["Retry simulated merge", "merge"]],
                    merged: [["Leader: publish implementation tasks", "publish"]]
                })[panel.stage] || []
                PlanningButton {
                    required property var modelData
                    text: modelData[0]
                    enabled: modelData[1] !== "lock" || !panel.round.impactTask || panel.round.impactRevision === panel.round.revision
                    objectName: "planningAction-" + modelData[1]
                    onClicked: panel.runStageAction(modelData[1])
                }
            }
        }
        Flow {
            width: parent.width
            spacing: panel.px(8)
            PlanningButton { visible: !!panel.round; text: "Open leader conversation"; onClicked: panel.leaderRequested() }
            PlanningButton { visible: !!panel.round; text: "Open Markdown plan"; enabled: !!panel.round && panel.round.revision > 0; onClicked: panel.planRequested() }
            PlanningButton { visible: !panel.round; text: "Reopen Planning"; onClicked: panel.reopenRequested() }
            PlanningButton { text: "Decision"; visible: !!panel.round && !!panel.round.decision; onClicked: panel.referenceRequested("decision") }
            PlanningButton { text: panel.round && panel.round.missingAtlas ? "Atlas unavailable" : "Open Atlas"; visible: !!panel.round && !!panel.round.atlas; onClicked: panel.referenceRequested("atlas") }
            Repeater {
                model: panel.mergedPlans
                PlanningButton {
                    required property var modelData
                    text: "Merged round " + modelData.number + " · v" + modelData.revision
                    onClicked: panel.historyRequested(modelData)
                }
            }
        }
    }
}
