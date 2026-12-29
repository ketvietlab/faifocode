// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import FaifoCodeMock.Native

// One editor-style tab per open document/session, scoped to the conversation.
Rectangle {
    id: pane
    objectName: "workspaceDetailsPane"

    required property var window
    property var session: null
    property var planRun: null
    property string pullRequestTeam: ""
    property string pullRequestConversation: ""
    property string pullRequestScope: ""
    property bool pullRequestsOnly: false
    property bool reportEvidence: false
    readonly property var document: session ? session.current : null
    readonly property int tabCount: session ? session.tabs.length : 0
    readonly property string tab: document ? document.kind : ""
    // The close action: hides the pane beside the conversation, or leaves the Editor view.
    property string closeText: "Hide content pane"
    signal closeRequested()
    signal planRequested()
    function px(n) { return FaifoTheme.px(n, FaifoTheme.zoom) }
    function icon(kind) {
        return ({ terminal: "terminal", plan: "check-all", report: "view-list", pullRequests: "pull-request", requestDiff: "compare", rewind: "restore", build: "package", browser: "globe", diff: "compare", changes: "compare", atlas: "layers", file: "file-code" })[kind] || "file-text"
    }
    // A file of the worktree; `path` is its folder (Fixtures.explorer), src/trails by default.
    function openFile(name, path) {
        const folder = path === undefined ? "src/trails" : path
        const known = Object.assign({
            "licensing.md": Mock.resourceText(":/docs/licensing.md")
        }, Fixtures.sources)
        session.open("file", (folder ? folder + "/" : "") + name, name, known[name] || name + " · sample file\n")
    }
    function openContent(kind) {
        if (!session) return
        if (kind === "terminal") session.newTerminal()
        else if (kind === "plan") session.open("plan", "conversation-plan", "Plan", "")
        else if (kind === "atlas") session.open("atlas", "first-field-entry.ketatlas", "first-field-entry.ketatlas", "")
        else if (kind === "report") session.open("report", "conversation-report", "Report", "")
        else if (kind === "pullRequests") session.open("pullRequests", "pull-requests", "Pull requests", "")
        else if (kind === "build") session.open("build", "build-and-test", "Build and test", "")
        else if (kind === "rewind") session.open("rewind", "turn-history", "Turn history", "")
        else session.open("changes", "conversation-changes", "Changes", "")
    }
    // One tab for each pull request, so two of them can be open.
    function openRequestDiff(number) { session.open("requestDiff", String(number), "#" + number + " diff", "") }
    function openTabMenu() { tabMenu.popup(allTabsButton, 0, allTabsButton.height) }
    function showAllPullRequests() { pullRequestsLoader.item.showAll = true }

    color: FaifoTheme.t.panelBg

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            spacing: 0
            FaifoTabBar {
                id: documentTabs
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                currentIndex: pane.session ? pane.session.tabs.findIndex(t => t.id === pane.session.currentId) : -1
                // Repeater insertion finishes after the initial currentIndex binding.
                // Reveal the selected document after the strip has laid out its tabs.
                function revealCurrent() {
                    if (currentIndex < 0) return
                    contentItem.forceLayout()
                    contentItem.positionViewAtIndex(currentIndex, ListView.Contain)
                }
                function selectRelative(delta) {
                    if (!pane.session || !pane.session.tabs.length) return
                    const next = Math.max(0, Math.min(pane.session.tabs.length - 1, currentIndex + delta))
                    pane.session.select(pane.session.tabs[next].id)
                }
                onCurrentIndexChanged: Qt.callLater(revealCurrent)
                onCountChanged: Qt.callLater(revealCurrent)
                onWidthChanged: Qt.callLater(revealCurrent)
                Component.onCompleted: Qt.callLater(revealCurrent)
                Repeater {
                    model: pane.session ? pane.session.tabs : []
                    FaifoTabButton {
                        id: documentTab
                        required property var modelData
                        // The agent's pages have one tab each, named by the page.
                        readonly property var page: modelData.kind === "browser" ? pane.window.flows.browser.page(modelData.path) : null
                        objectName: "contentTab-" + modelData.kind + (page ? "-" + modelData.path : "")
                        text: page && modelData.title.length > 24 ? modelData.title.slice(0, 23).trim() + "…" : modelData.title
                        iconName: pane.icon(modelData.kind)
                        closable: true
                        width: implicitWidth
                        onClicked: pane.session.select(modelData.id)
                        onCloseRequested: {
                            // Closing destroys this tab, and with it the names around it.
                            const owner = pane
                            const tab = modelData
                            owner.session.close(tab.id)
                            if (tab.kind === "browser")
                                owner.window.flows.browser.closedByUser(tab.path, owner.session.tabs.filter(t => t.kind === "browser").length)
                            if (owner.pullRequestsOnly && owner.tabCount === 0)
                                owner.closeRequested()
                        }
                        Keys.onLeftPressed: event => { documentTabs.selectRelative(-1); event.accepted = true }
                        Keys.onRightPressed: event => { documentTabs.selectRelative(1); event.accepted = true }
                        FaifoToolTip { visible: documentTab.hovered; text: documentTab.page ? (documentTab.page.title ? documentTab.page.title + "\n" : "") + documentTab.page.origin + documentTab.page.path
                                            : ["terminal", "pullRequests", "requestDiff"].includes(modelData.kind) ? modelData.title : modelData.path }
                    }
                }
            }
            Rectangle {
                readonly property var strip: FaifoTheme.tabBarRecipe(FaifoTheme.dark, FaifoTheme.zoom)
                implicitHeight: strip.height
                implicitWidth: actions.implicitWidth + pane.px(8)
                color: strip.background
                Rectangle { width: 1; height: parent.height; color: parent.strip.border }
                Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: parent.strip.border }
                Row {
                    id: actions
                    anchors.centerIn: parent
                    FaifoIconButton { id: addButton; objectName: "openContentButton"; visible: !pane.pullRequestsOnly; iconName: "plus"; text: "Open content"; onClicked: addMenu.popup(addButton, 0, addButton.height) }
                    FaifoIconButton { id: allTabsButton; iconName: "chevron-down"; text: "Open tabs"; onClicked: pane.openTabMenu() }
                    FaifoIconButton { iconName: "panel-right-close"; text: pane.closeText; onClicked: pane.closeRequested() }
                }
            }
        }

        Loader {
            id: pullRequestsLoader
            Layout.fillWidth: true
            Layout.fillHeight: true
            active: pane.tab === "pullRequests"
            visible: active
            sourceComponent: PullRequestsPane {
                window: pane.window
                scope: pane.pullRequestScope
                teamId: pane.pullRequestTeam
                conversationNumber: pane.pullRequestConversation
            }
        }

        Basic.ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            visible: ["changes", "diff", "atlas", "report"].includes(pane.tab)

            Column {
                x: pane.px(16)
                y: pane.px(16)
                width: scroll.availableWidth - 2 * x
                spacing: pane.px(14)

                // The conversation's work report: every item reported, by group.
                TurnReportCard {
                    visible: pane.tab === "report"
                    width: parent.width
                    report: Fixtures.turnReport
                    ledger: true
                    openItem: pane.reportEvidence ? "picker-dialog" : ""
                }
                FaifoChangedFiles {
                    visible: pane.tab === "changes"
                    width: parent.width
                    files: Fixtures.changedFiles
                    note: "develop · uncommitted"
                    onFileActivated: index => {
                        const file = Fixtures.changedFiles[index]
                        pane.session.open("diff", file.path + "/" + file.name, file.name + " · diff", file.diff)
                    }
                    footer: FaifoButton {
                        text: "Open Source Control"
                        controlSize: FaifoTheme.ControlSize.Small
                        onClicked: pane.window.openSourceControl()
                    }
                }
                FaifoPaneHeader {
                    visible: pane.tab === "changes" || (pane.tab === "report" && pane.reportEvidence)
                    width: parent.width
                    title: Fixtures.changedFiles[0].name
                    iconName: "compare"
                }
                FaifoDiffView {
                    visible: pane.tab === "changes" || (pane.tab === "report" && pane.reportEvidence)
                    width: parent.width
                    lines: parseUnified(Fixtures.sampleDiff)
                }
                FaifoDiffView {
                    id: diff
                    visible: pane.tab === "diff"
                    width: parent.width
                    lines: parseUnified(pane.document ? pane.document.body : "")
                }

                Repeater {
                    model: pane.tab === "atlas" ? [
                        { title: "First field entry", detail: Fixtures.atlasSummary + " · preview validated" }
                    ] : []
                    Rectangle {
                        required property var modelData
                        width: parent.width
                        height: atlasColumn.implicitHeight + pane.px(28)
                        radius: pane.px(7)
                        color: FaifoTheme.t.pageBg
                        border.color: FaifoTheme.t.panelBorder
                        Column {
                            id: atlasColumn
                            x: pane.px(14)
                            y: pane.px(14)
                            spacing: pane.px(8)
                            Row {
                                spacing: pane.px(8)
                                FaifoIcon { name: "layers"; box: pane.px(16); color: FaifoTheme.t.accentText }
                                Text { text: modelData.title; color: FaifoTheme.t.textMain; font.family: FaifoTheme.fontFamily; font.pixelSize: pane.px(14); font.weight: Font.Medium }
                            }
                            Text { text: modelData.detail; color: FaifoTheme.t.textMuted; font.family: FaifoTheme.fontFamily; font.pixelSize: pane.px(12) }
                            Row {
                                spacing: pane.px(6)
                                FaifoButton { text: "Edit"; controlSize: FaifoTheme.ControlSize.Small; iconName: "edit"; onClicked: pane.window.showScreen("atlas") }
                                FaifoButton { text: "Open in browser"; controlSize: FaifoTheme.ControlSize.Small; variant: FaifoTheme.ButtonVariant.Ghost; iconName: "open"; onClicked: pane.window.notify("Opened in the browser") }
                            }
                        }
                    }
                }
            }
        }

        Loader {
            active: !!pane.planRun
            visible: active && pane.tab === "plan"
            Layout.fillWidth: true
            Layout.fillHeight: true
            sourceComponent: ConversationPlan { window: pane.window; run: pane.planRun }
        }

        Loader {
            active: pane.tab === "file" || pane.tab === "terminal"
            visible: active
            Layout.fillWidth: true
            Layout.fillHeight: true
            sourceComponent: ContentDocument { session: pane.session }
        }
        Loader {
            active: pane.tab === "requestDiff"
            visible: active
            Layout.fillWidth: true
            Layout.fillHeight: true
            sourceComponent: RequestDiffPane { window: pane.window; number: pane.tab === "requestDiff" ? Number(pane.document.path) : 0 }
        }
        Loader {
            active: pane.tab === "build"
            visible: active
            Layout.fillWidth: true
            Layout.fillHeight: true
            sourceComponent: BuildPane { window: pane.window; conversation: pane.window.conversation }
        }
        Loader {
            active: pane.tab === "rewind"
            visible: active
            Layout.fillWidth: true
            Layout.fillHeight: true
            sourceComponent: RewindPane { window: pane.window; number: pane.window.conversation.number }
        }
        Loader {
            active: pane.tab === "browser"
            visible: active
            Layout.fillWidth: true
            Layout.fillHeight: true
            sourceComponent: BrowserPane { window: pane.window; pageId: pane.document ? pane.document.path : ""; agentName: pane.window.providerName(pane.window.conversation.providerId || "claude") }
        }
        Item {
            visible: !pane.document
            Layout.fillWidth: true
            Layout.fillHeight: true
            Column {
                anchors.centerIn: parent
                spacing: pane.px(12)
                Text { text: "No open content"; color: FaifoTheme.t.textMuted; font.family: FaifoTheme.fontFamily; font.pixelSize: pane.px(14) }
                FaifoButton { text: "New terminal"; iconName: "terminal"; onClicked: pane.openContent("terminal") }
            }
        }
    }
    FaifoMenu {
        id: addMenu
        FaifoMenuItem { text: "New terminal"; iconName: "terminal"; onTriggered: pane.openContent("terminal") }
        FaifoMenuItem { text: "TrailList.qml"; iconName: "file-code"; onTriggered: pane.openFile("TrailList.qml") }
        FaifoMenuItem { text: "TrailRow.qml"; iconName: "file-code"; onTriggered: pane.openFile("TrailRow.qml") }
        FaifoMenuItem { text: "Conversation plan"; iconName: "check-all"; enabled: !!pane.planRun; onTriggered: pane.planRequested() }
        FaifoMenuItem { text: "Changes"; iconName: "compare"; onTriggered: pane.openContent("changes") }
        FaifoMenuItem { objectName: "openWorkReportItem"; text: "Work report"; iconName: "view-list"; onTriggered: pane.openContent("report") }
        FaifoMenuItem { objectName: "openBuildItem"; text: "Build and test"; iconName: "package"; onTriggered: pane.openContent("build") }
        FaifoMenuItem { objectName: "openTurnHistoryItem"; text: "Turn history"; iconName: "restore"; onTriggered: pane.openContent("rewind") }
        FaifoMenuItem { text: "first-field-entry.ketatlas"; iconName: "layers"; onTriggered: pane.openContent("atlas") }
    }
    FaifoMenu {
        id: tabMenu
        Repeater {
            model: pane.session ? pane.session.tabs : []
            FaifoMenuItem {
                required property var modelData
                text: modelData.title
                iconName: pane.icon(modelData.kind)
                checkable: true
                checked: pane.session.currentId === modelData.id
                onTriggered: pane.session.select(modelData.id)
            }
        }
    }
}
