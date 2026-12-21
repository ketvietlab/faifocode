// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import "WorkflowData.js" as Data

// Settings → Worktree setup: the commands each repository runs in a new worktree. Saving them
// runs nothing, and any change needs a new approval.
Column {
    id: page
    required property var window
    readonly property var setup: window.flows.setup
    property string repo: window.navigator.setupRepository
    readonly property var config: setup.configs[repo]
    readonly property string base: Data.bases[repo][0]
    readonly property string problem: config ? setup.setupError(config) : ""
    readonly property bool approved: setup.isApproved(repo, base)
    readonly property bool narrow: width < px(420)
    function px(v) { return FaifoTheme.px(v, FaifoTheme.zoom) }
    // The fields hold what is being typed; the model has the parsed values.
    function fill() { commands.text = config.commands.join("\n"); folder.text = config.folder }
    onRepoChanged: Qt.callLater(fill)
    Component.onCompleted: fill()
    spacing: px(20)

    FlowText { width: parent.width; size: 14; text: "These commands prepare a worktree, such as configuring a build. A new worktree is ready to edit without them. They run only when you ask, and only after you approved exactly these commands, this folder and this machine. A build on a Runner uses them too and asks for its own approval." }
    FaifoFieldRow {
        width: parent.width
        stacked: page.narrow
        label: "Repository"
        FaifoSelect {
            objectName: "setupRepository"
            width: parent.width
            Accessible.name: "Repository"
            model: Data.repositories
            currentIndex: Data.repositories.indexOf(page.repo)
            onActivated: index => page.window.navigator.setupRepository = Data.repositories[index]
        }
    }
    FaifoFieldRow {
        width: parent.width
        stacked: page.narrow
        label: "Machine"
        FaifoSelect {
            objectName: "setupMachine"
            width: parent.width
            Accessible.name: "Machine"
            model: Data.machines
            currentIndex: Data.machines.indexOf(page.config.machine)
            onActivated: index => page.setup.edit(page.repo, { machine: Data.machines[index] })
        }
    }
    FaifoFieldRow {
        width: parent.width
        stacked: page.narrow
        label: "Folder"
        help: "Inside the new worktree. A dot is its top folder."
        error: page.problem
        FaifoTextField {
            id: folder
            objectName: "setupFolder"
            width: parent.width
            Accessible.name: "Folder"
            invalid: page.problem !== ""
            onTextEdited: page.setup.edit(page.repo, { folder: text })
        }
    }
    FaifoFieldRow {
        width: parent.width
        stacked: page.narrow
        label: "Commands"
        help: "One on each line. They run in this order and stop at the first that fails."
        FaifoTextArea {
            id: commands
            objectName: "setupCommands"
            width: parent.width
            minimumLines: 3
            maximumLines: 8
            input.font.family: FaifoTheme.monoFontFamily
            input.Accessible.name: "Commands"
            input.onTextEdited: page.setup.editCommands(page.repo, text)
        }
    }
    Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
    Row {
        spacing: page.px(8)
        FlowText { anchors.verticalCenter: parent.verticalCenter; size: 15; font.weight: Font.Medium; color: FaifoTheme.t.textMain; text: "What runs" }
        FaifoBadge {
            objectName: "setupApproval"
            anchors.verticalCenter: parent.verticalCenter
            text: !page.config.commands.length ? "No setup" : page.approved ? "Approved" : "Needs approval"
            tone: page.approved ? FaifoTheme.BadgeTone.Success : page.config.commands.length ? FaifoTheme.BadgeTone.Warning : FaifoTheme.BadgeTone.Neutral
        }
    }
    SetupSummary { visible: page.config.commands.length > 0; width: parent.width; setup: page.setup; repo: page.repo; base: page.base }
    FaifoButton {
        objectName: "setupApprove"
        visible: !page.approved && page.config.commands.length > 0
        enabled: page.problem === ""
        text: "Approve these commands"
        variant: FaifoTheme.ButtonVariant.Primary
        onClicked: { if (page.setup.approve(page.repo, page.base)) page.window.notify("Approved for " + page.repo) }
    }
}
