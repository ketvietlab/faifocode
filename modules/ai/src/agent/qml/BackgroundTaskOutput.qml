import QtQuick
import Faifo
import QtQuick.Controls
import QtQuick.Layouts

// One opened background task: its command or subagent summary, facts, the output read so far and
// the task id. The bar places it under the opened task's card.
Rectangle {
    id: outputPane
    required property var taskBar
    readonly property var task: taskBar.openedTask
    readonly property var target: task && taskBar.github(task) ? taskBar.githubTarget(task) : null
    objectName: "backgroundTaskOutput"
    height: paneColumn.implicitHeight + FaifoTheme.px(16, FaifoTheme.zoom)
    radius: FaifoTheme.px(8, FaifoTheme.zoom)
    color: FaifoTheme.codeBlockRecipe(FaifoTheme.dark, FaifoTheme.zoom).background
    border.width: 1
    border.color: FaifoTheme.codeBlockRecipe(FaifoTheme.dark, FaifoTheme.zoom).border

    ColumnLayout {
        id: paneColumn
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: FaifoTheme.px(8, FaifoTheme.zoom)
        spacing: FaifoTheme.px(6, FaifoTheme.zoom)

        Text {
            Layout.fillWidth: true
            visible: text.length > 0
            text: !outputPane.task ? "" : outputPane.taskBar.github(outputPane.task) ? (outputPane.target ? outputPane.target.name : "") : outputPane.task.kind === "agent" ? [outputPane.task.summary, outputPane.task.last_tool ? "Last tool: " + outputPane.task.last_tool : "", outputPane.task.result || outputPane.task.error || ""].filter(line => line).join("\n") : (outputPane.task.command || "")
            color: FaifoTheme.t.textSecondary
            font.family: outputPane.task && outputPane.task.kind === "agent" ? FaifoTheme.fontFamily : agentHost.monoFontFamily
            font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
            wrapMode: Text.Wrap
            maximumLineCount: 6
            elide: Text.ElideRight
        }
        BackgroundTaskFacts {
            Layout.fillWidth: true
            task: outputPane.task
            taskBar: outputPane.taskBar
        }
        ScrollView {
            id: outputScroll
            visible: outputPane.task !== undefined && !taskBar.github(outputPane.task) && (outputPane.task.kind !== "agent" || outputPane.task.schema_version !== undefined)
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(outputText.implicitHeight, FaifoTheme.px(220, FaifoTheme.zoom))
            clip: true
            TextEdit {
                id: outputText
                objectName: "backgroundTaskOutputText"
                width: outputScroll.availableWidth
                readOnly: true
                textFormat: TextEdit.PlainText
                selectByMouse: true
                wrapMode: TextEdit.WrapAnywhere
                text: taskBar.pane.output !== undefined ? (taskBar.pane.output || "No output yet.") : taskBar.pane.loading ? "Loading output…" : "No output read."
                color: taskBar.pane.error ? FaifoTheme.t.danger : FaifoTheme.t.textMain
                font.family: agentHost.monoFontFamily
                font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                // New output lands at the bottom; keep it in view as it refreshes.
                onTextChanged: Qt.callLater(() => {
                    const flick = outputScroll.contentItem;
                    flick.contentY = Math.max(0, flick.contentHeight - flick.height);
                })
            }
        }
        // A GitHub job has no output: the run or pull request itself is on GitHub.
        FaifoButton {
            objectName: "backgroundTaskOpenOnGitHub"
            visible: !!outputPane.target
            text: "Open on GitHub"
            controlSize: FaifoTheme.ControlSize.Small
            onClicked: Qt.openUrlExternally(outputPane.target.url)
        }
        Text {
            Layout.fillWidth: true
            visible: !!taskBar.pane.error && !(outputPane.task && taskBar.github(outputPane.task))
            text: taskBar.pane.error || ""
            textFormat: Text.PlainText
            color: FaifoTheme.t.danger
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
            wrapMode: Text.Wrap
        }
        FaifoButton {
            objectName: "backgroundTaskOutputRetry"
            visible: !!taskBar.pane.error && !(outputPane.task && taskBar.github(outputPane.task))
            text: "Retry output"
            controlSize: FaifoTheme.ControlSize.Small
            enabled: !taskBar.offline && taskBar.canRead && !taskBar.pane.loading
            onClicked: agentHost.requestBackgroundTaskOutput(taskBar.pane.taskId)
        }
        RowLayout {
            visible: outputScroll.visible && taskBar.pane.output !== undefined
            Layout.fillWidth: true
            Text {
                Layout.fillWidth: true
                text: (taskBar.pane.truncated ? "Some output is no longer retained" : taskBar.pane.hasMore ? "Output page · more available" : "Output read") + (taskBar.pane.displayTruncated ? " · showing the latest 64K characters" : "") + (outputPane.task && taskBar.live(outputPane.task) && !taskBar.offline ? " · refreshes every 2 s" : "")
                color: FaifoTheme.t.textMuted
                font.family: FaifoTheme.fontFamily
                font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                elide: Text.ElideRight
            }
            FaifoButton {
                objectName: "backgroundTaskOutputMore"
                visible: !!taskBar.pane.nextCursor
                text: taskBar.pane.loading ? "Loading…" : taskBar.pane.hasMore ? "Read more" : "Refresh"
                enabled: !taskBar.offline && taskBar.canRead && !taskBar.pane.loading && !taskBar.pane.error
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: agentHost.requestBackgroundTaskOutput(taskBar.pane.taskId)
            }
            FaifoButton {
                variant: FaifoTheme.ButtonVariant.Ghost
                text: "Copy output"
                font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                onClicked: agentHost.copyText(taskBar.pane.output || "")
            }
        }
        TextEdit {
            objectName: "backgroundTaskOutputFooter"
            Layout.fillWidth: true
            visible: text.length > 0
            readOnly: true
            selectByMouse: true // the task id is for support and logs
            textFormat: TextEdit.PlainText
            wrapMode: TextEdit.WrapAnywhere // a task id has no break points
            text: outputPane.task ? taskBar.outputFooter(outputPane.task) : ""
            color: FaifoTheme.t.textMuted
            font.family: FaifoTheme.fontFamily
            font.pixelSize: taskBar.barRecipe.fontPixels
        }
    }
}
