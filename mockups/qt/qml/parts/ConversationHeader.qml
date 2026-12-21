// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo
import FaifoCodeMock

// The conversation's 44 px header: the Git | Editor | Chat view switch, reference, title,
// worktree, reviewer and the pane toggles. A member's role shows in the sidebar.
Rectangle {
    id: header

    required property var window
    required property var conversation
    // The conversation's team and role, when it is a member of one (Main.teamOf).
    readonly property var membership: {
        const team = window && window.teamOf ? window.teamOf(conversation.number) : null
        const who = team ? team.members.find(m => m.number === conversation.number) : null
        return who ? { team: team, role: who.role } : null
    }
    property bool detailsOpen: false
    // "chat": the transcript in the middle, content in the pane on the right. "editor": the
    // explorer and content in the middle, the conversation on the right (as Edit an Atlas).
    // "git": the worktree's changes and their diff in the middle, the conversation on the right.
    property string viewMode: "chat"
    readonly property var viewModes: ["git", "editor", "chat"]
    property var planRun: null

    // The agent that reviews each finished turn and replies here, by conversation number.
    // A reviewer never merges. The running conversation starts with one, for the mock.
    property var reviewers: ({ "9410": "Claude · Opus 5.5" })
    readonly property string reviewer: reviewers[conversation.number] || ""
    readonly property var reviewCandidates: {
        const found = []
        for (const r of Fixtures.repositories)
            for (const c of r.conversations)
                if (c.number !== header.conversation.number && c.canReview)
                    found.push(c)
        return found
    }

    signal toggleDetails(string tab)
    signal viewModeRequested(string mode)

    function openReviewerMenu() { reviewerMenu.popup(reviewerButton, 0, reviewerButton.height) }
    function chooseReviewer(name) {
        const next = Object.assign({}, reviewers)
        if (name)
            next[conversation.number] = name
        else
            delete next[conversation.number]
        reviewers = next
        window.notify(name ? name + " reviews each finished turn of @agent/" + conversation.number
                           : "Turns finish without a review")
    }

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    // With the sidebar hidden, the window buttons and the sidebar toggle sit over the
    // header's left (Main.titleInset); its content starts after them.
    readonly property real inset: window && window.titleInset ? window.titleInset : 0
    readonly property real start: inset > 0 ? inset + px(8) : px(10)

    implicitHeight: px(44)
    color: FaifoTheme.t.pageBg

    // The header is the window's title bar: drag to move, double-click to zoom.
    TitleBarArea { anchors.fill: parent }

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: FaifoTheme.t.panelBorder
    }

    // The header gives way from the right as the conversation narrows (the details pane takes
    // half the workspace): the Reviewer label first, then the title elides to its
    // minimum, then the worktree keeps only its icon, then the number (the sidebar shows it),
    // then Compact window and New conversation (the sidebar and the menus have both). Changes,
    // Terminal and Report stay while the details pane is open; they switch its tab.
    readonly property real gap: px(8)
    // The view switch leads the header at a fixed place, so switching views never moves it.
    readonly property real switchRoom: viewSwitch.visible ? viewSwitch.implicitWidth + px(12) : 0
    readonly property real room: width - start - px(6) - switchRoom - actions.width - px(10) - px(24)
    readonly property real minimumTitle: px(80)
    // Measured from the buttons, not the row, so hiding the global pair cannot feed back.
    readonly property int iconActions: 2 + (window.compact ? 0 : 1) + 3
    readonly property real fullActionsWidth: iconActions * compactButton.implicitWidth
        + (planButton.visible ? planButton.implicitWidth + actions.spacing : 0)
        + (iconActions - 1) * actions.spacing
    readonly property bool globalActions: window.compact
        || width - start - px(6) - switchRoom - fullActionsWidth - px(10) - px(24) >= compactWorktreeProbe.implicitWidth
           + minimumTitle + compactReviewerProbe.implicitWidth + 2 * gap
    readonly property bool fullWorktree: numberLabel.implicitWidth + worktreeProbe.implicitWidth
                                         + minimumTitle + compactReviewerProbe.implicitWidth + 3 * gap <= room
    readonly property bool showNumber: numberLabel.implicitWidth + compactWorktreeProbe.implicitWidth
                                       + minimumTitle + compactReviewerProbe.implicitWidth + 3 * gap <= room
    readonly property real fixedWidth: (numberLabel.visible ? numberLabel.implicitWidth + gap : 0)
                                       + (worktreeButton.visible ? worktreeButton.implicitWidth + gap : 0)
    // A team's member is reviewed by its team's reviewer, so it has no Reviewer choice.
    readonly property real reviewerRoom: membership ? 0 : reviewerProbe.implicitWidth
    readonly property bool fullReviewer: fixedWidth + titleButton.implicitWidth + gap
                                         + reviewerRoom <= room

    // Off-screen measures of the worktree and Reviewer buttons.
    Row {
        visible: false
        FaifoButton {
            id: worktreeProbe
            controlSize: FaifoTheme.ControlSize.Small
            iconName: "branch"
            text: worktreeButton.fullText
        }
        FaifoButton {
            id: compactWorktreeProbe
            controlSize: FaifoTheme.ControlSize.Small
            iconName: "branch"
            text: "▾"
        }
        FaifoButton {
            id: compactReviewerProbe
            controlSize: FaifoTheme.ControlSize.Small
            iconName: "eye"
            text: "▾"
        }
        FaifoButton {
            id: reviewerProbe
            controlSize: FaifoTheme.ControlSize.Small
            iconName: "eye"
            text: reviewerButton.fullText
        }
    }

    // How the conversation lays out its content; each conversation keeps its own choice.
    FaifoSegmentedControl {
        id: viewSwitch
        visible: !header.window.compact
        x: header.start
        anchors.verticalCenter: parent.verticalCenter
        options: ["Git", "Editor", "Chat"]
        currentIndex: header.viewModes.indexOf(header.viewMode)
        onActivated: index => header.viewModeRequested(header.viewModes[index])
        FaifoToolTip {
            visible: viewSwitch.hovered
            text: "Git: changes and their diff. Editor: files and content. Both keep the "
                  + "conversation on the right. Chat: the conversation in the middle, content on the right."
        }
    }

    Row {
        x: header.start + header.px(6) + header.switchRoom
        anchors.verticalCenter: parent.verticalCenter
        spacing: header.gap

        Text {
            id: numberLabel
            visible: header.showNumber
            anchors.verticalCenter: parent.verticalCenter
            text: "@agent/" + header.conversation.number
            color: FaifoTheme.t.textMuted
            font.family: FaifoTheme.monoFontFamily
            font.pixelSize: header.px(14)
        }

        Basic.AbstractButton {
            id: titleButton
            anchors.verticalCenter: parent.verticalCenter
            width: Math.max(header.minimumTitle, Math.min(implicitWidth, header.room - header.fixedWidth
                            - (reviewerButton.visible ? reviewerButton.implicitWidth + header.gap : 0)))
            hoverEnabled: true
            text: header.conversation.title
            onDoubleClicked: header.window.renameDialog.open()
            FaifoToolTip { visible: titleButton.hovered; text: "Double-click to rename" }
            background: null
            contentItem: Text {
                text: titleButton.text
                elide: Text.ElideRight
                color: FaifoTheme.t.textMain
                font.family: FaifoTheme.fontFamily
                font.pixelSize: header.px(15)
                font.weight: Font.Medium
            }
        }

        FaifoButton {
            id: worktreeButton
            visible: !header.window.compact
            anchors.verticalCenter: parent.verticalCenter
            controlSize: FaifoTheme.ControlSize.Small
            iconName: "branch"
            readonly property bool planning: !!header.conversation.planningContext
            readonly property string fullText: header.conversation.worktree + (planning ? "" : "  ▾")
            text: header.fullWorktree ? fullText : planning ? "" : "▾"
            enabled: !planning
            onClicked: header.window.picker.open()
            FaifoToolTip {
                visible: worktreeButton.hovered && !header.fullWorktree
                text: "Worktree: " + header.conversation.worktree
            }
        }

        FaifoButton {
            id: reviewerButton
            visible: !header.window.compact && !header.membership
            anchors.verticalCenter: parent.verticalCenter
            controlSize: FaifoTheme.ControlSize.Small
            variant: header.reviewer ? FaifoTheme.ButtonVariant.Secondary : FaifoTheme.ButtonVariant.Ghost
            iconName: "eye"
            readonly property string fullText: (header.reviewer ? "Reviewer · " + header.reviewer : "Reviewer") + "  ▾"
            text: header.fullReviewer ? fullText : "▾"
            onClicked: header.openReviewerMenu()
            FaifoToolTip {
                visible: reviewerButton.hovered && !reviewerMenu.visible
                text: (header.fullReviewer ? "" : (header.reviewer ? "Reviewer: " + header.reviewer + ". " : "Reviewer. "))
                      + "An agent reviews each finished turn and replies to this conversation. Reviewers never merge."
            }
        }
    }

    Row {
        id: actions
        anchors.right: parent.right
        anchors.rightMargin: header.px(10)
        anchors.verticalCenter: parent.verticalCenter
        spacing: header.px(2)

        FaifoIconButton {
            id: compactButton
            visible: header.globalActions
            iconName: header.window.compact ? "fullscreen" : "shrink"
            text: header.window.compact ? "Leave compact window" : "Compact window"
            onClicked: header.window.setCompact(!header.window.compact)
        }
        FaifoIconButton {
            id: newButton
            visible: header.globalActions
            iconName: "compose"
            text: "New conversation"
            onClicked: header.window.showScreen("workspace/welcome")
        }
        FaifoIconButton {
            visible: !header.window.compact
            iconName: "layers"
            text: "Atlases"
            checkable: true
            checked: header.detailsOpen
            onClicked: header.toggleDetails("atlas")
        }
        PlanProgressButton {
            id: planButton
            visible: !!header.conversation.hasPlan
            run: header.planRun
            onClicked: header.toggleDetails("plan")
        }
        FaifoIconButton {
            iconName: "compare"
            text: "Changes"
            onClicked: header.toggleDetails("changes")
        }
        FaifoIconButton {
            iconName: "terminal"
            text: "Terminal"
            onClicked: header.toggleDetails("terminal")
        }
        PullRequestsButton {
            objectName: "workspacePullRequests"
            hasOpenPullRequests: header.window.flows.requestsFor(Fixtures.pullRequests, "", header.window.repository, header.conversation.number).some(r => r.state === "Open")
            onClicked: header.toggleDetails("pullRequests")
        }
    }

    FaifoMenu {
        id: reviewerMenu
        FaifoMenuItem {
            text: "No reviewer"
            description: "Turns finish without a review"
            checkable: true
            checked: header.reviewer === ""
            onTriggered: header.chooseReviewer("")
        }
        FaifoMenuSection { text: "New review agent" }
        FaifoMenuItem {
            text: "Claude · Opus 5.5"
            description: "Starts a reviewer in this worktree, read only"
            iconName: "bot"
            checkable: true
            checked: header.reviewer === text
            onTriggered: header.chooseReviewer(text)
        }
        // As the app (ADR 0067, faifocode#295): Codex reviews only with Full access, and a new
        // reviewer starts read only, so a new Codex reviewer is listed but disabled.
        FaifoMenuItem {
            text: "Codex · GPT-5.6 Sol"
            description: "Codex can review only with Full access. Choose a Codex conversation with Full access below."
            iconName: "bot"
            enabled: false
        }
        FaifoMenuSection { text: "Existing conversation" }
        // Appended in order after the section: a Repeater inside a Menu misplaces its items.
        Instantiator {
            model: header.reviewCandidates
            onObjectAdded: (index, object) => reviewerMenu.addItem(object)
            onObjectRemoved: (index, object) => reviewerMenu.removeItem(object)
            FaifoMenuItem {
                required property var modelData
                readonly property string label: "@agent/" + modelData.number
                text: modelData.title
                description: label + " · " + modelData.worktree
                iconName: "chat"
                checkable: true
                checked: header.reviewer === label
                onTriggered: header.chooseReviewer(label)
            }
        }
    }
}
