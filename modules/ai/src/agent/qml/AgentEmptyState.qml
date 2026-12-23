import Faifo
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts

// A new conversation, as the mock's workspace/welcome draws it: the mark, a question, where
// the Agent works, and starters in two columns at the transcript's reading width. It scrolls on
// its own when a short or zoomed viewport cannot show every starter.
Flickable {
    id: emptyState
    required property var workspace
    readonly property real column: Math.min(width - FaifoTheme.px(48, FaifoTheme.zoom), FaifoTheme.px(760, FaifoTheme.zoom))
    readonly property string place: {
        const repository = agentHost.repositoryName || "";
        const branch = agentHost.executionBranch || "";
        if (repository && branch) return "Your Agent works in " + repository + " on " + branch + ". ";
        if (repository) return "Your Agent works in " + repository + ". ";
        return "";
    }
    objectName: "agentEmptyState"
    clip: true
    contentWidth: width
    contentHeight: welcome.y + welcome.implicitHeight + FaifoTheme.px(24, FaifoTheme.zoom)
    interactive: contentHeight > height
    boundsBehavior: Flickable.StopAtBounds
    Basic.ScrollBar.vertical: Basic.ScrollBar { policy: emptyState.interactive ? Basic.ScrollBar.AsNeeded : Basic.ScrollBar.AlwaysOff }

    Column {
        id: welcome
        x: (emptyState.width - width) / 2
        y: FaifoTheme.px(24, FaifoTheme.zoom)
        width: emptyState.column
        spacing: FaifoTheme.px(18, FaifoTheme.zoom)
        topPadding: FaifoTheme.px(90, FaifoTheme.zoom)

        Image {
            anchors.horizontalCenter: parent.horizontalCenter
            width: FaifoTheme.px(44, FaifoTheme.zoom)
            height: width
            sourceSize: Qt.size(width * 2, height * 2)
            // The approved FaifoCode mark, as on the mock's welcome.
            objectName: "agentEmptyStateMark"
            source: "qrc:/agent/icons/faifocode-mark-128.png"
            fillMode: Image.PreserveAspectFit
            smooth: true
            mipmap: true
            Accessible.name: "FaifoCode"
        }
        Text {
            objectName: "agentEmptyStateTitle"
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: agentHost.agentAvailable ? "What will you create today?"
                  : agentHost.hostName.length > 0 ? "FaifoEngine is not reachable on " + agentHost.hostName + "."
                  : "Codex is not available on this "
                    + (Qt.platform.os === "osx" ? "Mac" : Qt.platform.os === "windows" ? "PC" : "computer") + "."
            color: FaifoTheme.t.textMain
            wrapMode: Text.Wrap
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.px(26, FaifoTheme.zoom)
            font.weight: Font.DemiBold
            Accessible.role: Accessible.Heading
        }
        Text {
            objectName: "agentEmptyStatePlace"
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: agentHost.agentAvailable
                  ? emptyState.place + "Ask anything or start from an idea."
                  : "Install or reconnect Codex to continue. Your workspace and drafts are preserved."
            color: FaifoTheme.t.textSecondary
            wrapMode: Text.Wrap
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.px(14, FaifoTheme.zoom)
        }
        Grid {
            id: starters
            // A provider setup guide takes their place above the composer, as in the mock.
            visible: !emptyState.workspace.providerSetupShown
            // Two columns, as in the mock; one when the workspace is too narrow for both.
            readonly property bool paired: emptyState.column >= FaifoTheme.px(480, FaifoTheme.zoom)
            anchors.horizontalCenter: parent.horizontalCenter
            columns: paired ? 2 : 1
            spacing: FaifoTheme.px(10, FaifoTheme.zoom)
            topPadding: FaifoTheme.px(12, FaifoTheme.zoom)
            Repeater {
                // The title becomes the prompt.
                model: [
                    { icon: "layers", title: "Explain this repository",
                      caption: "Architecture, modules and entry points" },
                    { icon: "compare", title: "Review my changes",
                      caption: "Review diffs, find issues and suggest fixes" },
                    { icon: "palette", title: "Design a new screen",
                      caption: "Start an Atlas from a prompt" },
                    { icon: "terminal", title: "Fix the failing tests",
                      caption: "Run the tests, then fix what fails" }
                ]
                delegate: FaifoSuggestion {
                    required property var modelData
                    objectName: "workspaceSuggestion"
                    width: starters.paired ? (emptyState.column - starters.spacing) / 2 : emptyState.column
                    text: modelData.title
                    caption: modelData.caption
                    iconName: modelData.icon
                    enabled: agentHost.agentAvailable
                    onClicked: emptyState.workspace.useSuggestion(modelData.title)
                }
            }
        }
    }
}
