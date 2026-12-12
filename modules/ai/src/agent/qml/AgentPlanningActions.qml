// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo as Kit

Kit.FaifoQuestionCard {
    id: root
    objectName: "agentPlanningActions"

    required property var member
    readonly property var plan: member.owner_planning || ({})
    readonly property bool available: !!plan.id
    readonly property bool waitingForLock: plan.state === "waiting_owner" && !plan.scope_locked
    readonly property string pendingTask: plan.pending_task || ""
    readonly property bool canFinalize: plan.scope_locked && !plan.wrong_target_merge
        && (plan.state === "approved" || plan.state === "merge_failed" || plan.merge_recovery)

    label: qsTr("Planning · Revision %1").arg(plan.revision || "")
    question: plan.merge_error || (pendingTask !== "" && waitingForLock
        ? qsTr("Decide what happens to running task %1 before locking.").arg(pendingTask)
        : waitingForLock
            ? qsTr("Review the plan and lock its scope.")
            : plan.state === "draft"
                ? qsTr("The leader is preparing this revision.")
                : plan.state === "merging" && !plan.merge_recovery
                    ? qsTr("Finalizing the plan…")
                    : qsTr("Scope locked. Finalize to merge the plan into Integration."))

    function request(action, taskId) {
        agentHost.requestOwnerPlanning(action, member.team_id, plan.id, plan.revision, taskId || "")
    }

    Flow {
        width: parent.width
        spacing: Kit.FaifoTheme.px(8, Kit.FaifoTheme.zoom)

        Kit.FaifoButton {
            objectName: "agentPlanningOpen"
            text: qsTr("Open Plan")
            controlSize: Kit.FaifoTheme.ControlSize.Small
            variant: Kit.FaifoTheme.ButtonVariant.Secondary
            activeFocusOnTab: true
            enabled: !root.plan.open_pending
            onClicked: root.request("open")
        }

        Kit.FaifoButton {
            objectName: "agentPlanningLock"
            visible: root.waitingForLock || root.plan.state === "draft"
            text: qsTr("Lock")
            controlSize: Kit.FaifoTheme.ControlSize.Small
            variant: Kit.FaifoTheme.ButtonVariant.Primary
            activeFocusOnTab: true
            enabled: root.waitingForLock && root.pendingTask === "" && !root.plan.action_pending
            onClicked: root.request("lock")
        }

        Kit.FaifoButton {
            objectName: "agentPlanningFinalize"
            visible: root.canFinalize
            text: root.plan.state === "merge_failed" || root.plan.merge_recovery
                ? qsTr("Retry Finalization") : qsTr("Finalize Plan")
            controlSize: Kit.FaifoTheme.ControlSize.Small
            variant: Kit.FaifoTheme.ButtonVariant.Primary
            activeFocusOnTab: true
            enabled: !root.plan.action_pending
            onClicked: root.request("finalize")
        }

        Kit.FaifoButton {
            visible: root.waitingForLock && root.pendingTask !== ""
            text: qsTr("Keep current scope")
            controlSize: Kit.FaifoTheme.ControlSize.Small
            variant: Kit.FaifoTheme.ButtonVariant.Secondary
            activeFocusOnTab: true
            enabled: !root.plan.action_pending
            onClicked: root.request("keep", root.pendingTask)
        }

        Kit.FaifoButton {
            visible: root.waitingForLock && root.pendingTask !== ""
            text: qsTr("Apply after merge")
            controlSize: Kit.FaifoTheme.ControlSize.Small
            variant: Kit.FaifoTheme.ButtonVariant.Secondary
            activeFocusOnTab: true
            enabled: !root.plan.action_pending
            onClicked: root.request("apply", root.pendingTask)
        }
    }
}
