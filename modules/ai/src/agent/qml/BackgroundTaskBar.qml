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
    // Only this turn's jobs: those still live and those that ended after the newest user
    // message. Earlier ones stay in the daemon's registry but leave the bar.
    readonly property real turnStartedAt: Number(registry.turnStartedAt || 0)
    function inTurn(task) {
        if (live(task) || !(turnStartedAt > 0))
            return true;
        return typeof task.ended_at !== "number" || task.ended_at >= turnStartedAt;
    }
    // A job whose output is asked for from elsewhere (Attention) is listed while it is open.
    readonly property var turnTasks: registryTasks.filter(task => inTurn(task) || opened(task))
    readonly property var tasks: turnTasks.filter(task => live(task) || opened(task) || dismissedTasks.indexOf(taskKey(task)) < 0)
    function opened(task) {
        return paneTaskId !== "" && task.task_id === paneTaskId;
    }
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
    // The opened output names its task.
    function outputFooter(task) {
        const parts = [];
        if (task.schema_version !== undefined)
            parts.push("Task " + task.task_id);
        return parts.join(" · ");
    }
    // A GitHub job watches a workflow run or a pull request's checks; it has no output of its own.
    function github(task) {
        return task.kind === "github";
    }
    // A worktree setup a person approved (session.setup.start, or for a team's task).
    function setup(task) {
        return !!(task.execution || {}).worktree_setup;
    }
    function setupQueued(task) {
        // Its approval is stored: it asks only when a team's worktree changed before its turn.
        if (task.permission_approved === false)
            return "Waiting for your answer · its worktree changed";
        const labels = task.execution.worktree_setup.runs_on || [];
        return labels.length ? "Waiting for a Runner with " + labels.join(", ") : "Waiting for another setup on this machine";
    }
    function githubTarget(task) {
        const execution = task.execution || {};
        const host = String(execution.host || "github.com");
        const repository = String(execution.repository || "");
        if (!/^[a-z0-9.-]+$/i.test(host) || !/^[a-z0-9_.-]+\/[a-z0-9_.-]+$/i.test(repository))
            return null;
        const pullRequest = Number(execution.pull_request || 0);
        if (pullRequest > 0)
            return { label: "GitHub pull request", name: repository + " #" + pullRequest, url: "https://" + host + "/" + repository + "/pull/" + pullRequest };
        const run = String(execution.run_id || "");
        if (!/^[0-9]+$/.test(run))
            return null;
        const attempt = Number(execution.attempt || 0);
        return { label: "GitHub run", name: repository + " run " + run + (attempt > 1 ? " · attempt " + attempt : ""), url: "https://" + host + "/" + repository + "/actions/runs/" + run + (attempt > 0 ? "/attempts/" + attempt : "") };
    }
    function githubLabel(task) {
        const target = githubTarget(task);
        return target ? target.label : "GitHub";
    }
    // What GitHub reported when the watch ended, in words.
    function githubOutcome(task) {
        const result = task.result && typeof task.result === "object" ? task.result : {};
        const outcome = String(result.outcome || task.reason || "");
        return ({
                success: "succeeded",
                neutral: "ended neutral",
                skipped: "was skipped",
                failure: "failed",
                cancelled: "was cancelled",
                timed_out: "timed out",
                action_required: "needs action",
                startup_failure: "failed to start",
                stale: "went stale",
                head_changed: "has a new head commit",
                pr_closed: "was closed",
                connection_error: "could not be read from GitHub",
                unknown_conclusion: "ended without a conclusion"
            })[outcome] || (outcome ? "ended: " + outcome : "");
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
            return setup(task) ? setupQueued(task) : "Queued · waiting to start";
        if (state(task) === "starting")
            return "Starting…";
        if (!live(task)) {
            const outcome = github(task) ? githubOutcome(task) : "";
            const reported = task.reason === "worker_restart" ? "FaifoCode restarted while it ran" : task.reason === "session_closed" ? "Ended with its conversation" : task.reason === "approval_withdrawn" ? "Its approval was withdrawn while it waited" : task.reason === "worktree_replaced" ? "Its worktree was replaced while it waited" : outcome ? githubLabel(task) + " " + outcome : task.error || task.result || "";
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
            : github(task) ? githubLabel(task) : "Shell";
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
    readonly property int openedIndex: tasks.findIndex(task => task.task_id === pane.taskId)
    // The opened task's row. Bumped on each rebuilt delegate, as itemAt is not a notifier.
    property int rowsRevision: 0
    readonly property Item outputAnchor: {
        rowsRevision;
        return openedIndex >= 0 && openedIndex < taskRepeater.count ? taskRepeater.itemAt(openedIndex) : null;
    }
    readonly property real outputPaneHeight: outputPane.visible ? outputPane.height : 0
    // Opening a task scrolls its card and output into view once the rows are laid out. Each
    // registry update rebuilds the rows and moves the anchor; that leaves the scroll alone.
    readonly property string paneTaskId: String(pane.taskId || "")
    property string revealedTask: ""
    onPaneTaskIdChanged: {
        if (paneTaskId)
            collapsed = false;
    }
    onOutputAnchorChanged: {
        if (!outputAnchor && !paneTaskId)
            revealedTask = "";
        else if (outputAnchor && revealedTask !== paneTaskId) {
            revealedTask = paneTaskId;
            revealTimer.restart();
        }
    }
    Timer {
        id: revealTimer
        interval: 50
        onTriggered: bar.revealOutput()
    }
    function revealOutput() {
        if (!outputAnchor || !outputPane.visible)
            return;
        const flick = taskScroll.contentItem;
        let desired = flick.contentY;
        const bottom = outputPane.y + outputPane.height;
        if (bottom > desired + flick.height)
            desired = bottom - flick.height;
        if (outputAnchor.y < desired)
            desired = outputAnchor.y;
        flick.contentY = Math.max(0, Math.min(desired, flick.contentHeight - flick.height));
    }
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
        const total = plural(turnTasks.length, "background task");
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
        if (turnTasks.some(task => state(task) !== "completed"))
            return "Status unknown · " + total;
        return total;
    }
    // The newest task by creation time; the list's order puts live tasks first. Without times
    // the later record wins, as the daemon lists jobs oldest first.
    readonly property var latestTask: {
        let latest = undefined;
        let latestAt = -Infinity;
        for (const task of turnTasks) {
            const at = [task.created_at, task.started_at, task.ended_at].find(value => typeof value === "number" && value > 0) ?? -Infinity;
            if (latest === undefined || at >= latestAt) {
                latest = task;
                latestAt = at;
            }
        }
        return latest;
    }
    // With nothing running, the header shows how the newest task ended; an older failure keeps
    // its own card. Dismiss only hides a row: the turn's newest task still speaks. Another
    // page may hold newer tasks, so a paged list stays unknown.
    readonly property string headerStatus: offline || registry.error ? "unknown"
        : hasLiveTasks ? (tasks.some(task => live(task) && state(task) !== "queued") ? "live" : "queued")
        : registry.nextCursor || latestTask === undefined ? "unknown"
        : ({
                completed: "completed",
                failed: "failed",
                timed_out: "failed",
                interrupted: "interrupted",
                stopped: "stopped",
                cancelled: "stopped"
            })[state(latestTask)] ?? "unknown"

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
        while (ancestor && ancestor !== taskContent)
            ancestor = ancestor.parent;
        if (!ancestor)
            return;
        const flick = taskScroll.contentItem;
        const top = focused.mapToItem(taskContent, 0, 0).y;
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
        running: bar.windowVisible && !bar.offline && bar.openedTask !== undefined && (bar.openedTask.kind !== "agent" || bar.openedTask.schema_version !== undefined) && !bar.github(bar.openedTask) && bar.live(bar.openedTask) && !bar.attention(bar.openedTask) && !bar.pane.loading && !bar.pane.error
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
                    font.pixelSize: Math.round(toggle.bodyPixels) - 1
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
            // The opened output scrolls with its card; the rows around it keep their own share.
            Layout.preferredHeight: bar.collapsed ? 0 : Math.min(taskContent.implicitHeight, FaifoTheme.px(bar.outputPaneHeight > 0 ? 160 : 240, FaifoTheme.zoom) + bar.outputPaneHeight)
            visible: !bar.collapsed
            clip: true
            contentWidth: availableWidth
            contentHeight: taskContent.implicitHeight
            Item {
                id: taskContent
                width: taskScroll.availableWidth
                implicitHeight: taskRows.implicitHeight
                ColumnLayout {
                    id: taskRows
                    width: parent.width
                    spacing: bar.barRecipe.rowGap
                    Repeater {
                        id: taskRepeater
                        model: bar.collapsed ? [] : bar.tasks
                        onItemAdded: ++bar.rowsRevision
                        onItemRemoved: ++bar.rowsRevision
                        delegate: BackgroundTaskItem {
                            taskBar: bar
                        }
                    }
                }

                // Laid over the opened row's slot, right under that task's card. Made when a task
                // first opens, once the rows are in the window: built with the scroll view, before
                // it moved into the flickable, its layouts were never laid out and it had no
                // height. It then stays, hidden while no task is open.
                Loader {
                    id: outputPane
                    active: bar.openedTask !== undefined || item !== null
                    visible: !bar.collapsed && bar.openedTask !== undefined && bar.outputAnchor !== null
                    y: bar.outputAnchor ? bar.outputAnchor.y + bar.outputAnchor.height - height : 0
                    width: taskContent.width
                    sourceComponent: BackgroundTaskOutput {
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
