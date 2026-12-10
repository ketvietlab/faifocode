import QtQuick
import Faifo
import QtQuick.Controls
import QtQuick.Layouts

// Daemon-managed jobs and legacy drain-only tasks share one owner-scoped strip.
// The daemon owns the list; this only shows it, opens one task's output and asks to stop one.
Rectangle {
    id: bar
    required property var workspace

    property var dismissedTasks: []
    function taskKey(task) {
        return taskScope + ":" + String(task.task_id) + ":" + String(task.started_at || "") + ":" + String(task.ended_at || "");
    }
    readonly property var registryTasks: agentHost.backgroundTasks || []
    readonly property var tasks: registryTasks.filter(task => live(task) || dismissedTasks.indexOf(taskKey(task)) < 0)
    readonly property var barRecipe: FaifoTheme.taskBarRecipe(FaifoTheme.dark, FaifoTheme.zoom, false, false, true, false)
    readonly property var pane: agentHost.backgroundTaskOutput || ({})
    readonly property bool offline: registry.connected === false || agentHost.presentationState.connection === "unavailable"
    property bool collapsed: false
    property string confirmingStop: ""
    property real now: Date.now()
    readonly property bool windowVisible: visible && Window.window !== null && Window.window.visible && Window.window.visibility !== Window.Minimized

    readonly property var registry: agentHost.backgroundTaskState || ({})
    readonly property string taskScope: String(registry.scope || workspace.transcriptScope || "")
    property string confirmationScope: ""
    onRegistryChanged: {
        const scope = String(registry.scope || "");
        if (scope !== confirmationScope) {
            confirmingStop = "";
            confirmationScope = scope;
        }
    }
    readonly property bool canRead: registry.canRead !== false
    readonly property bool canControl: registry.canControl !== false
    readonly property bool hasLiveTasks: tasks.some(task => live(task))
    function state(task) {
        return task.state || task.status || "unknown";
    }
    function live(task) {
        return ["queued", "starting", "running", "stopping"].indexOf(state(task)) >= 0;
    }
    function canStop(task) {
        return !offline && canControl && ["queued", "starting", "running"].indexOf(state(task)) >= 0;
    }
    function rowStatus(task) {
        if (live(task) && !canStop(task))
            return FaifoTheme.TaskStatus.Stopping;
        return ({
                queued: FaifoTheme.TaskStatus.Running,
                starting: FaifoTheme.TaskStatus.Running,
                running: FaifoTheme.TaskStatus.Running,
                stopping: FaifoTheme.TaskStatus.Stopping,
                completed: FaifoTheme.TaskStatus.Completed,
                failed: FaifoTheme.TaskStatus.Failed,
                timed_out: FaifoTheme.TaskStatus.Failed
            })[state(task)] ?? FaifoTheme.TaskStatus.Stopped;
    }
    // Only what a reader must act on or know about this task sits under its card.
    function details(task) {
        const lines = [];
        const completion = task.completion || ({});
        const hold = ({
                user_stopped: "the conversation was stopped",
                team_paused: "the team is paused",
                team_budget: "the team used its automatic turns",
                waiting_for_user: "the agent is waiting for your reply",
                waiting_for_approval: "an approval is pending"
            })[completion.reason];
        if (hold && completion.status !== "suppressed")
            lines.push("Agent follow-up on hold · " + hold);
        else if (completion.status)
            lines.push(({
                    pending: "Agent follow-up pending",
                    delivered: "Agent follow-up delivered",
                    suppressed: "Agent follow-up suppressed"
                })[completion.status] + (completion.reason ? " · " + completion.reason : ""));
        return lines.join("\n");
    }
    // The opened output names its task.
    function outputFooter(task) {
        const parts = [];
        if (task.schema_version !== undefined)
            parts.push("Task " + task.task_id);
        return parts.join(" · ");
    }
    function plural(count, word) {
        return count + " " + word + (count === 1 ? "" : "s");
    }
    function elapsed(task) {
        const started = task.started_at;
        const ended = live(task) ? bar.now : task.ended_at;
        const ms = !live(task) && typeof task.duration_ms === "number" ? task.duration_ms : typeof started === "number" && started > 0 && typeof ended === "number" ? ended - started : null;
        if (ms === null || !Number.isFinite(ms) || ms < 0)
            return "";
        if (ms < 1000)
            return "<1s";
        const seconds = Math.floor(ms / 1000);
        const parts = [];
        const hours = Math.floor(seconds / 3600);
        const minutes = Math.floor(seconds / 60) % 60;
        if (hours)
            parts.push(hours + "h");
        if (minutes)
            parts.push(minutes + "m");
        if (seconds % 60)
            parts.push(seconds % 60 + "s");
        return parts.join(" ");
    }
    function tokens(count) {
        return count >= 1000 ? Math.round(count / 1000) + "k" : String(count);
    }
    function meta(task) {
        if (state(task) === "stopping")
            return "Stopping…";
        if (state(task) === "queued")
            return "Queued · waiting to start";
        if (state(task) === "starting")
            return "Starting…";
        if (!live(task)) {
            const reported = task.reason === "worker_restart" ? "FaifoCode restarted while it ran" : task.reason === "session_closed" ? "Ended with its conversation" : task.error || task.result || "";
            const duration = elapsed(task);
            if (reported.length > 0)
                return duration ? reported + " · " + duration : reported;
            const status = ({
                    completed: "Completed",
                    failed: "Failed",
                    stopped: "Stopped",
                    cancelled: "Cancelled",
                    timed_out: "Timed out",
                    interrupted: "Interrupted"
                })[state(task)] || "Status unknown";
            if (!duration)
                return status;
            return status + (state(task) === "completed" ? " in " : " after ") + duration;
        }
        const duration = elapsed(task);
        const summary = task.kind === "agent"
            ? "Subagent · " + plural(task.tool_uses || 0, "tool") + " · " + tokens(task.total_tokens || 0) + " tokens"
            : "Shell";
        return duration ? summary + " · " + duration : summary;
    }
    function statusColor(task) {
        if (bar.offline && live(task))
            return FaifoTheme.t.textMuted;
        return ({
                running: FaifoTheme.t.accent,
                stopping: FaifoTheme.t.warning,
                completed: FaifoTheme.t.positive,
                failed: FaifoTheme.t.danger,
                stopped: FaifoTheme.t.textMuted,
                cancelled: FaifoTheme.t.textMuted,
                timed_out: FaifoTheme.t.danger,
                interrupted: FaifoTheme.t.warning
            })[state(task)] || FaifoTheme.t.textMuted;
    }
    function openTask(task) {
        if (pane.taskId === task.task_id)
            agentHost.closeBackgroundTaskOutput();
        else
            agentHost.requestBackgroundTaskOutput(task.task_id);
    }
    readonly property var openedTask: tasks.find(task => task.task_id === pane.taskId)
    // The list can include history and may be paged. Its counts are not turn state.
    readonly property string activeSummary: {
        const counts = {running: 0, queued: 0, starting: 0, stopping: 0};
        for (const task of tasks) {
            if (live(task))
                ++counts[state(task)];
        }
        return ["running", "starting", "stopping", "queued"]
            .filter(status => counts[status] > 0)
            .map(status => counts[status] + " " + status)
            .join(" · ");
    }
    readonly property string headline: {
        const total = plural(registryTasks.length, "background task");
        if (offline)
            return "Offline · " + total + " last known";
        if (registry.error)
            return "Task list unavailable · " + total + " last known";
        if (activeSummary)
            return activeSummary + " · " + total;
        if (headerStatus === "completed")
            return "Completed · " + total;
        if (headerStatus === "failed")
            return "Failed jobs · " + total;
        if (headerStatus === "interrupted")
            return "Interrupted jobs · " + total;
        if (headerStatus === "stopped")
            return "Stopped or cancelled jobs · " + total;
        if (registry.loading)
            return "Loading background tasks…";
        if (registryTasks.some(task => state(task) !== "completed"))
            return "Status unknown · " + total;
        return total;
    }
    // Dismiss only hides a row. It cannot turn the registry's result into success.
    readonly property string headerStatus: offline || registry.error ? "unknown"
        : hasLiveTasks ? (tasks.some(task => live(task) && state(task) !== "queued") ? "live" : "queued")
        : registryTasks.some(task => ["failed", "timed_out"].includes(state(task))) ? "failed"
        : registryTasks.some(task => state(task) === "interrupted") ? "interrupted"
        : registryTasks.some(task => ["stopped", "cancelled"].includes(state(task))) ? "stopped"
        : !registry.loading && !registry.nextCursor && registryTasks.length > 0 && registryTasks.every(task => state(task) === "completed") ? "completed" : "unknown"

    objectName: "backgroundTaskBar"
    visible: tasks.length > 0 || !!registry.error || !!registry.loading
    implicitHeight: visible ? column.implicitHeight : 0
    // The mock's strip has no panel of its own: the toggle, then one row per task.
    color: "transparent"
    Accessible.role: Accessible.Grouping
    Accessible.name: "Background tasks"

    function revealTaskFocus() {
        const hostWindow = bar.Window.window;
        const focused = hostWindow ? hostWindow.activeFocusItem : null;
        let ancestor = focused;
        while (ancestor && ancestor !== taskRows)
            ancestor = ancestor.parent;
        if (!ancestor)
            return;
        const flick = taskScroll.contentItem;
        const top = focused.mapToItem(taskRows, 0, 0).y;
        const bottom = top + focused.height;
        const desired = top < flick.contentY ? top : bottom > flick.contentY + flick.height ? bottom - flick.height : flick.contentY;
        flick.contentY = Math.max(0, Math.min(desired, flick.contentHeight - flick.height));
    }
    Connections {
        target: bar.Window.window
        function onActiveFocusItemChanged() {
            Qt.callLater(bar.revealTaskFocus);
        }
    }

    Timer {
        // Elapsed time ticks locally; the daemon reports progress only every few seconds.
        objectName: "backgroundTaskElapsedTimer"
        running: bar.windowVisible && bar.hasLiveTasks && !bar.offline
        interval: 1000
        repeat: true
        onTriggered: bar.now = Date.now()
    }
    Timer {
        running: bar.windowVisible && !bar.offline && bar.openedTask !== undefined && (bar.openedTask.kind !== "agent" || bar.openedTask.schema_version !== undefined) && bar.live(bar.openedTask) && !bar.attention(bar.openedTask) && !bar.pane.loading && !bar.pane.error
        interval: 2000
        onTriggered: agentHost.requestBackgroundTaskOutput(bar.pane.taskId)
    }
    onTasksChanged: {
        if (confirmingStop && !tasks.some(task => task.task_id === confirmingStop && bar.canStop(task)))
            confirmingStop = "";
    }

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        spacing: bar.barRecipe.rowGap

        AbstractButton {
            id: toggle
            objectName: "backgroundTaskBarHeader"
            readonly property var recipe: FaifoTheme.taskBarRecipe(FaifoTheme.dark, FaifoTheme.zoom, hovered, down, enabled, visualFocus)
            readonly property real bodyPixels: FaifoTheme.markdownRecipe(FaifoTheme.dark, FaifoTheme.zoom).bodyPixels
            Layout.maximumWidth: parent.width
            hoverEnabled: true
            opacity: recipe.opacity
            leftPadding: recipe.paddingInline
            rightPadding: recipe.paddingInline
            implicitWidth: leftPadding + rightPadding + toggleContent.implicitWidth
            implicitHeight: Math.max(recipe.height, headerLabel.implicitHeight + 2 * recipe.spacing)
            Accessible.name: bar.headline + (bar.collapsed ? ", collapsed" : ", expanded")
            onClicked: bar.collapsed = !bar.collapsed
            contentItem: Row {
                id: toggleContent
                spacing: toggle.recipe.spacing
                FaifoIcon {
                    objectName: "backgroundTaskBarStatusIcon"
                    anchors.verticalCenter: parent.verticalCenter
                    name: bar.headerStatus === "live" ? "loading" : FaifoTheme.iconForLucide(
                        bar.headerStatus === "completed" ? "circle-check"
                        : bar.headerStatus === "failed" ? "circle-x"
                        : bar.headerStatus === "queued" ? "clock"
                        : ["interrupted", "stopped"].includes(bar.headerStatus) ? "circle-stop" : "info")
                    box: toggle.recipe.iconSize
                    color: bar.headerStatus === "live" ? FaifoTheme.t.accentText
                        : bar.headerStatus === "completed" ? FaifoTheme.t.positive
                        : bar.headerStatus === "failed" ? FaifoTheme.t.danger
                        : bar.headerStatus === "interrupted" ? FaifoTheme.t.warning : toggle.recipe.text
                }
                Text {
                    id: headerLabel
                    objectName: "backgroundTaskBarLabel"
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(0, Math.min(implicitWidth, toggle.Layout.maximumWidth - toggle.leftPadding - toggle.rightPadding - 2 * toggle.recipe.spacing - toggle.recipe.iconSize - toggle.recipe.chevronSize))
                    text: bar.headline
                    textFormat: Text.PlainText
                    color: toggle.recipe.text
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: toggle.bodyPixels
                    elide: Text.ElideRight
                }
                FaifoIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    name: bar.collapsed ? "chevron-up" : "chevron-down"
                    box: toggle.recipe.chevronSize
                    color: toggle.recipe.text
                }
            }
            background: Rectangle {
                radius: toggle.recipe.radius
                color: toggle.recipe.background
                border.width: toggle.recipe.focusRing.a > 0 ? 2 : 0
                border.color: toggle.recipe.focusRing
            }
        }

        ScrollView {
            id: taskScroll
            objectName: "backgroundTaskRows"
            Layout.fillWidth: true
            Layout.preferredHeight: bar.collapsed ? 0 : Math.min(taskRows.implicitHeight, FaifoTheme.px(bar.openedTask ? 160 : 240, FaifoTheme.zoom))
            visible: !bar.collapsed
            clip: true
            contentWidth: availableWidth
            ColumnLayout {
                id: taskRows
                width: taskScroll.availableWidth
                spacing: bar.barRecipe.rowGap
                Repeater {
                    model: bar.collapsed ? [] : bar.tasks
                    delegate: BackgroundTaskItem {
                        taskBar: bar
                    }
                }
            }
        }
        Text {
            Layout.fillWidth: true
            visible: !bar.collapsed && !!bar.registry.nextCursor
            leftPadding: bar.barRecipe.paddingInline
            rightPadding: bar.barRecipe.paddingInline
            text: (bar.registry.activeCount !== undefined ? plural(bar.registry.activeCount, "active task") + " · " : "") + plural(bar.tasks.length, "task") + " shown · more available"
            color: FaifoTheme.t.textMuted
            font.family: FaifoTheme.fontFamily
            font.pixelSize: bar.barRecipe.fontPixels
            wrapMode: Text.Wrap
        }
        Flow {
            Layout.fillWidth: true
            visible: !bar.collapsed && (!!bar.registry.nextCursor || !!bar.registry.error || !!bar.registry.loading)
            spacing: FaifoTheme.px(4, FaifoTheme.zoom)
            FaifoButton {
                objectName: "backgroundTasksLoadMore"
                visible: !!bar.registry.nextCursor
                text: "Load more tasks"
                enabled: !bar.offline && bar.canRead && !bar.registry.loading
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: agentHost.loadBackgroundTasks(true)
            }
            FaifoButton {
                objectName: "backgroundTasksRetry"
                visible: !!bar.registry.error
                text: "Retry task list"
                enabled: !bar.offline && bar.canRead && !bar.registry.loading
                controlSize: FaifoTheme.ControlSize.Small
                onClicked: agentHost.loadBackgroundTasks(false)
            }
        }
        Text {
            Layout.fillWidth: true
            visible: !bar.collapsed && (!!bar.registry.error || !!bar.registry.loading)
            text: bar.registry.error || "Loading task registry…"
            textFormat: Text.PlainText
            color: bar.registry.error ? FaifoTheme.t.danger : FaifoTheme.t.textMuted
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
            wrapMode: Text.Wrap
        }

        Rectangle {
            id: outputPane
            objectName: "backgroundTaskOutput"
            readonly property var task: bar.openedTask
            visible: !bar.collapsed && task !== undefined
            Layout.fillWidth: true
            Layout.topMargin: FaifoTheme.px(4, FaifoTheme.zoom)
            Layout.preferredHeight: visible ? paneColumn.implicitHeight + FaifoTheme.px(16, FaifoTheme.zoom) : 0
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
                    text: !outputPane.task ? "" : outputPane.task.kind === "agent" ? [outputPane.task.summary, outputPane.task.last_tool ? "Last tool: " + outputPane.task.last_tool : "", outputPane.task.result || outputPane.task.error || ""].filter(line => line).join("\n") : (outputPane.task.command || "")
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
                    taskBar: bar
                }
                ScrollView {
                    id: outputScroll
                    visible: outputPane.task !== undefined && (outputPane.task.kind !== "agent" || outputPane.task.schema_version !== undefined)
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
                        text: bar.pane.output !== undefined ? (bar.pane.output || "No output yet.") : bar.pane.loading ? "Loading output…" : "No output read."
                        color: bar.pane.error ? FaifoTheme.t.danger : FaifoTheme.t.textMain
                        font.family: agentHost.monoFontFamily
                        font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                        // New output lands at the bottom; keep it in view as it refreshes.
                        onTextChanged: Qt.callLater(() => {
                            const flick = outputScroll.contentItem;
                            flick.contentY = Math.max(0, flick.contentHeight - flick.height);
                        })
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: !!bar.pane.error
                    text: bar.pane.error || ""
                    textFormat: Text.PlainText
                    color: FaifoTheme.t.danger
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                    wrapMode: Text.Wrap
                }
                FaifoButton {
                    objectName: "backgroundTaskOutputRetry"
                    visible: !!bar.pane.error
                    text: "Retry output"
                    controlSize: FaifoTheme.ControlSize.Small
                    enabled: !bar.offline && bar.canRead && !bar.pane.loading
                    onClicked: agentHost.requestBackgroundTaskOutput(bar.pane.taskId)
                }
                RowLayout {
                    visible: outputScroll.visible && bar.pane.output !== undefined
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: (bar.pane.truncated ? "Some output is no longer retained" : bar.pane.hasMore ? "Output page · more available" : "Output read") + (bar.pane.displayTruncated ? " · showing the latest 64K characters" : "") + (outputPane.task && bar.live(outputPane.task) && !bar.offline ? " · refreshes every 2 s" : "")
                        color: FaifoTheme.t.textMuted
                        font.family: FaifoTheme.fontFamily
                        font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                        elide: Text.ElideRight
                    }
                    FaifoButton {
                        objectName: "backgroundTaskOutputMore"
                        visible: !!bar.pane.nextCursor
                        text: bar.pane.loading ? "Loading…" : bar.pane.hasMore ? "Read more" : "Refresh"
                        enabled: !bar.offline && bar.canRead && !bar.pane.loading && !bar.pane.error
                        controlSize: FaifoTheme.ControlSize.Small
                        onClicked: agentHost.requestBackgroundTaskOutput(bar.pane.taskId)
                    }
                    FaifoButton {
                        variant: FaifoTheme.ButtonVariant.Ghost
                        text: "Copy output"
                        font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                        onClicked: agentHost.copyText(bar.pane.output || "")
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
                    text: outputPane.task ? bar.outputFooter(outputPane.task) : ""
                    color: FaifoTheme.t.textMuted
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: bar.barRecipe.fontPixels
                }
            }
        }

        Text {
            visible: bar.offline && !bar.collapsed
            Layout.fillWidth: true
            Layout.margins: FaifoTheme.px(4, FaifoTheme.zoom)
            text: "FaifoEngine is unreachable. These tasks may have ended; Stop and live output return when it reconnects."
            color: FaifoTheme.t.textMuted
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
            wrapMode: Text.Wrap
        }
    }
}
