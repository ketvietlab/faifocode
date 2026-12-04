// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo
import KetPlusMock
import KetPlusMock.Native

// Files & Editor: the explorer, editor tabs, breadcrumb, a read-only code view and the
// status bars, and the terminal below the editor. Folders open and close; files open in tabs.
Item {
    id: screen

    required property var window
    // KétPlus (LiteMain.qml) puts Search beside the editor instead of the explorer, has one
    // status bar (singleStatusBar) and uses Ctrl on Windows and Linux.
    property bool explorerVisible: true
    property string productName: "KétPlus Pro"
    // KétPlus has one status bar: the branch, then the document's position and format.
    property bool singleStatusBar: false
    property alias terminal: terminalPanel
    property string quickOpenKey: "⌘ K"
    property var tabs: ["TrailList.qml", "release-checklist.md"]
    property string current: "TrailList.qml"
    property int cursorLine: 8

    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    readonly property var sources: ({
        "TrailList.qml": Fixtures.trailList,
        "TrailRow.qml": Fixtures.trailRow,
        "release-checklist.md": Fixtures.releaseChecklist,
        "design-system.md": Fixtures.designSystem,
        "licensing.md": Mock.resourceText(":/docs/licensing.md")
    })
    readonly property string source: sources[current] || ""
    // Markdown opens in Preview; each file keeps its own Preview or Source choice.
    property var markdownModes: ({})
    readonly property bool markdown: current.endsWith(".md")
    readonly property bool previewing: markdown && markdownModes[current] !== "source"

    function openFile(name) {
        if (!tabs.includes(name))
            tabs = tabs.concat([name])
        current = name
    }
    function setMarkdownMode(mode) {
        const next = Object.assign({}, markdownModes)
        next[current] = mode
        markdownModes = next
    }
    // Opens a file at a line, as a search result or Go to Line does: Markdown in Source, so
    // the line shows, scrolled into view.
    function openAt(name, line) {
        openFile(name)
        if (markdown)
            setMarkdownMode("source")
        cursorLine = line
        code.positionViewAtIndex(line - 1, ListView.Center)
    }

    Component.onCompleted: {
        if (window.editorFile !== "") {
            openFile(window.editorFile)
            if (window.editorSource)
                setMarkdownMode("source")
        }
    }
    Connections {
        target: screen.window
        function onEditorFileChanged() {
            if (screen.window.editorFile !== "")
                screen.openFile(screen.window.editorFile)
        }
        function onEditorSourceChanged() {
            if (screen.markdown)
                screen.setMarkdownMode(screen.window.editorSource ? "source" : "preview")
        }
    }
    readonly property var lines: source.replace(/\n$/, "").split("\n")

    // Code lines coloured by the kit's syntax highlighter (Két tokens), as code blocks are.
    readonly property var highlighted: markdown ? [] : FaifoTheme.highlightedLines(
        source.replace(/\n$/, ""), current.split(".").pop(), FaifoTheme.dark)

    // Markdown source: headings in the accent, the rest plain (URLs are not comments).
    function highlight(line, index) {
        if (!markdown)
            return highlighted[index] || ""
        const escape = s => s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/ /g, "&nbsp;")
        return /^#{1,6} /.test(line) ? "<font color='" + FaifoTheme.t.accentText + "'>" + escape(line) + "</font>"
                                     : escape(line)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            ExplorerPane {
                visible: screen.explorerVisible
                Layout.fillHeight: true
                Layout.preferredWidth: screen.px(248)
                window: screen.window
                current: screen.current
                onFileActivated: name => screen.openFile(name)
            }

            // Editor.
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 0
                    FaifoTabBar {
                        Layout.fillWidth: true
                        currentIndex: screen.tabs.indexOf(screen.current)
                        Repeater {
                            model: screen.tabs
                            FaifoTabButton {
                                required property string modelData
                                text: modelData
                                iconName: modelData.endsWith(".md") ? "file-text" : "file-code"
                                closable: true
                                width: implicitWidth
                                onClicked: screen.current = modelData
                                onCloseRequested: {
                                    screen.tabs = screen.tabs.filter(t => t !== modelData)
                                    if (screen.current === modelData)
                                        screen.current = screen.tabs[0] || ""
                                }
                            }
                        }
                    }
                    // The strip's own fill and rule, so overflowing tabs pass beneath the button.
                    Rectangle {
                        readonly property var strip: FaifoTheme.tabBarRecipe(FaifoTheme.dark, FaifoTheme.zoom)
                        implicitHeight: strip.height
                        implicitWidth: terminalButton.implicitWidth + screen.px(8)
                        color: strip.background
                        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: parent.strip.border }
                        Rectangle { width: 1; height: parent.height - 1; color: parent.strip.border }
                        FaifoIconButton {
                            id: terminalButton
                            anchors.centerIn: parent
                            iconName: "terminal"
                            text: "Toggle terminal"
                            onClicked: screen.window.editorTerminal = !screen.window.editorTerminal
                        }
                    }
                }

                FaifoBreadcrumb {
                    Layout.fillWidth: true
                    visible: screen.current !== ""
                    path: screen.markdown ? ["docs", screen.current]
                          : ["src", "trails", screen.current]
                    FaifoButton {
                        visible: !screen.current.endsWith(".md")
                        text: "View diff"
                        iconName: "compare"
                        variant: FaifoTheme.ButtonVariant.Ghost
                        controlSize: FaifoTheme.ControlSize.Small
                        onClicked: screen.window.showScreen("changes")
                    }
                }

                FaifoEmptyState {
                    visible: screen.current === ""
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    iconName: "file"
                    title: "No file open"
                    message: "Pick a file in the explorer or press " + screen.quickOpenKey + "."
                    actionText: "Quick search"
                    actionIcon: "search"
                    onActionTriggered: screen.window.spotlight.open()
                }

                Item {
                    visible: screen.current !== ""
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    ListView {
                        id: code
                        anchors.fill: parent
                        visible: !screen.previewing
                        clip: true
                        topMargin: screen.px(14)
                        model: screen.lines
                        boundsBehavior: Flickable.StopAtBounds
                        Basic.ScrollBar.vertical: Basic.ScrollBar {}
                        delegate: Rectangle {
                            required property string modelData
                            required property int index
                            width: code.width
                            height: screen.px(24.6)
                            color: index + 1 === screen.cursorLine ? FaifoTheme.t.accentSubtle : "transparent"
                            Text {
                                width: screen.px(48)
                                anchors.verticalCenter: parent.verticalCenter
                                horizontalAlignment: Text.AlignRight
                                text: index + 1
                                color: index + 1 === screen.cursorLine ? FaifoTheme.t.textSecondary : FaifoTheme.t.textMuted
                                font.family: FaifoTheme.monoFontFamily
                                font.pixelSize: screen.px(14)
                            }
                            Text {
                                x: screen.px(70)
                                anchors.verticalCenter: parent.verticalCenter
                                textFormat: Text.StyledText
                                text: screen.highlight(modelData, index)
                                color: FaifoTheme.t.textMain
                                font.family: FaifoTheme.monoFontFamily
                                font.pixelSize: screen.px(14)
                            }
                            TapHandler { onTapped: screen.cursorLine = index + 1 }
                        }
                    }

                    // Markdown Preview: the rendered document, at most 960 px wide.
                    Flickable {
                        id: preview
                        anchors.fill: parent
                        visible: screen.previewing
                        clip: true
                        contentHeight: document.height + screen.px(160)
                        boundsBehavior: Flickable.StopAtBounds
                        Basic.ScrollBar.vertical: Basic.ScrollBar {}
                        MarkdownView {
                            id: document
                            window: screen.window
                            x: Math.max(screen.px(32), (preview.width - width) / 2)
                            y: screen.px(28)
                            width: Math.min(preview.width - screen.px(64), screen.px(960))
                            markdown: screen.previewing ? screen.source : ""
                            onLinkActivated: link => screen.window.notify("Opens " + link)
                        }
                    }

                    // The floating Preview/Source switch: centred, 100 px above the document's
                    // bottom edge, on a raised surface.
                    Rectangle {
                        visible: screen.markdown
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: screen.px(100)
                        width: modeSwitch.implicitWidth + screen.px(8)
                        height: modeSwitch.implicitHeight + screen.px(8)
                        radius: screen.px(10)
                        color: FaifoTheme.t.panelBg
                        border.color: FaifoTheme.t.panelBorder
                        FaifoSegmentedControl {
                            id: modeSwitch
                            anchors.centerIn: parent
                            options: ["Preview", "Source"]
                            currentIndex: screen.previewing ? 0 : 1
                            onActivated: index => screen.setMarkdownMode(index === 0 ? "preview" : "source")
                        }
                    }
                }

                TerminalPanel {
                    id: terminalPanel
                    Layout.fillWidth: true
                    Layout.preferredHeight: screen.px(325)
                    visible: screen.window.editorTerminal
                    window: screen.window
                    onHideRequested: screen.window.editorTerminal = false
                }

                FaifoStatusBar {
                    Layout.fillWidth: true
                    visible: screen.current !== "" && !screen.singleStatusBar
                    trailing: [
                        FaifoStatusItem { text: "Ln " + screen.cursorLine + ", Col 34" },
                        FaifoStatusItem { text: "Spaces: 4" },
                        FaifoStatusItem { text: screen.current.endsWith(".md") ? "Markdown" : "QML" },
                        FaifoStatusItem { text: "UTF-8" }
                    ]
                }
            }
        }

        FaifoStatusBar {
            Layout.fillWidth: true
            visible: !screen.singleStatusBar
            FaifoStatusItem { text: "Local workspace"; iconName: "success" }
            trailing: [
                FaifoStatusItem { text: "UTF-8" },
                FaifoStatusItem { text: "LF" },
                FaifoStatusItem { text: screen.productName }
            ]
        }
        FaifoStatusBar {
            Layout.fillWidth: true
            visible: screen.singleStatusBar
            FaifoStatusItem { text: "develop"; iconName: "branch" }
            trailing: [
                FaifoStatusItem { text: "Ln " + screen.cursorLine + ", Col 34"; visible: screen.current !== "" },
                FaifoStatusItem { text: "Spaces: 4"; visible: screen.current !== "" },
                FaifoStatusItem {
                    text: screen.current.endsWith(".md") ? "Markdown" : "QML"
                    visible: screen.current !== ""
                },
                FaifoStatusItem { text: "UTF-8"; visible: screen.current !== "" },
                FaifoStatusItem { text: "LF"; visible: screen.current !== "" }
            ]
        }
    }
}
