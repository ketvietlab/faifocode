// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import Faifo as Kit

// The branch of the conversation's worktree, in the row below the composer. Pressing it opens the
// repository and worktree picker; a team leader's branch is set by its team and only explains
// itself.
Kit.FaifoButton {
    id: control

    // A narrow row keeps the icon and the chevron; the tooltip has the whole name.
    property bool iconOnly: false
    // The narrowest row has no room for the arrow either.
    property bool arrow: true

    readonly property var selectedConversation: {
        for (const conversation of agentHost.conversations || [])
            if (conversation.active)
                return conversation;
        return ({});
    }
    // ADR 0114 (#467): a member's role, set by its team, can lock the worktree scope.
    readonly property var teamRole: (agentHost.teamRoles || {})[selectedConversation.sessionId || ""] || null
    readonly property var selectedWorktree: {
        for (const candidate of agentHost.worktrees)
            if (candidate.selected)
                return candidate;
        return ({});
    }
    readonly property string integrationBranch: teamRole ? (teamRole.integration_branch || "") : ""
    readonly property bool locked: integrationBranch.length > 0
    // The leader's own copy of the integration branch; empty from an older daemon.
    readonly property string leaderBranch: teamRole ? (teamRole.leader_branch || "") : ""
    readonly property string branch: agentHost.executionBranch || selectedWorktree.branch || "workspace"
    readonly property string explanation: locked
        ? (leaderBranch.length > 0
           ? "The team leader works on " + leaderBranch + ", its own copy of " + integrationBranch
             + (branch === leaderBranch ? "" : ". Current checkout: " + branch)
           : "Team leaders use the team’s integration branch: " + integrationBranch
             + (branch === integrationBranch ? "" : ". Current checkout: " + branch))
        : (agentHost.repositoryName || "Repository") + " · " + branch

    readonly property real glyph: FaifoTheme.px(14, FaifoTheme.zoom)
    readonly property bool chevron: arrow && !locked
    readonly property real chrome: leftPadding + rightPadding + glyph
        + (iconOnly ? 0 : FaifoTheme.px(6, FaifoTheme.zoom))
        + (chevron ? glyph + FaifoTheme.px(6, FaifoTheme.zoom) : 0)

    objectName: "composerBranch"
    variant: Kit.FaifoTheme.ButtonVariant.Ghost
    controlSize: Kit.FaifoTheme.ControlSize.Small
    leftPadding: FaifoTheme.px(7, FaifoTheme.zoom)
    rightPadding: FaifoTheme.px(7, FaifoTheme.zoom)
    // As wide as the branch name, at most 200 points; a longer name elides in the middle.
    implicitWidth: iconOnly ? chrome : Math.min(Math.ceil(chrome + label.implicitWidth), FaifoTheme.px(200, FaifoTheme.zoom))
    text: branch
    focusPolicy: locked ? Qt.NoFocus : Qt.StrongFocus
    // A locked branch takes no hover fill, as nothing happens on a press.
    previewState: locked ? ({}) : null

    contentItem: Item {
        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: FaifoTheme.px(6, FaifoTheme.zoom)
            FaifoIcon {
                anchors.verticalCenter: parent.verticalCenter
                width: control.glyph
                height: control.glyph
                name: "branch"
                color: FaifoTheme.t.textSecondary
                box: control.glyph
            }
            Text {
                id: label
                objectName: "composerBranchLabel"
                anchors.verticalCenter: parent.verticalCenter
                visible: !control.iconOnly
                width: Math.min(implicitWidth, Math.max(0, control.width - control.chrome))
                text: control.text
                color: FaifoTheme.t.textSecondary
                elide: Text.ElideMiddle
                font.family: FaifoTheme.fontFamily
                font.pixelSize: control.recipe.fontPixels
            }
            FaifoIcon {
                anchors.verticalCenter: parent.verticalCenter
                objectName: "composerBranchChevron"
                visible: control.chevron
                width: control.glyph
                height: control.glyph
                name: FaifoTheme.iconForLucide("chevron-down")
                color: FaifoTheme.t.textMuted
                box: control.glyph
            }
        }
    }

    onClicked: if (!locked) agentHost.requestExecutionWorktree()
    Accessible.role: locked ? Accessible.StaticText : Accessible.Button
    Accessible.name: locked ? branch : "Choose Files and Source Control worktree"
    Accessible.description: explanation

    HoverHandler {
        id: hover
    }
    FaifoToolTip {
        objectName: "ketToolTip"
        visible: hover.hovered
        text: control.explanation
    }
}
