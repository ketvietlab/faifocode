import Faifo
import QtQuick
import Faifo as Kit
import QtQuick.Layouts

Kit.FaifoBanner {
    id: notice
    required property var workspace
    readonly property var state: agentHost.presentationState
    readonly property bool folderMissing: state.folder === "missing"
    readonly property bool historyFailed: state.history === "error"
    readonly property bool connectionUnavailable: state.connection === "unavailable"
    readonly property bool shown: folderMissing || historyFailed || connectionUnavailable
    title: folderMissing ? "Worktree folder was deleted" : historyFailed ? "Earlier messages could not be loaded" : "Agent connection unavailable"
    readonly property string detail: folderMissing ? "The agent keeps working from the repository's main worktree. If it recreates a worktree, the conversation moves there." : historyFailed ? "Visible messages remain available. Retry from the history control." : "Your draft and conversation are preserved until the Agent reconnects."

    objectName: "agentScopeNotice"
    visible: shown
    Layout.fillWidth: true
    Layout.leftMargin: Math.max(FaifoTheme.px(20, FaifoTheme.zoom), (parent.width - FaifoTheme.px(792, FaifoTheme.zoom)) / 2 + FaifoTheme.px(20, FaifoTheme.zoom))
    Layout.rightMargin: Layout.leftMargin
    Layout.topMargin: shown ? FaifoTheme.px(12, FaifoTheme.zoom) : 0
    Layout.preferredHeight: shown ? implicitHeight : 0
    tone: historyFailed ? Kit.FaifoTheme.BannerTone.Danger : folderMissing ? Kit.FaifoTheme.BannerTone.Warning : Kit.FaifoTheme.BannerTone.Info
    message: detail
    actionText: folderMissing ? "Choose worktree" : ""
    onActionTriggered: agentHost.requestExecutionWorktree()
}
