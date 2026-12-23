import QtQuick
import Faifo
import QtQuick.Layouts

// The opened managed job's facts, one a line: when it was queued or created, its timeout,
// and what happens when it ends. A turn that ends on a live job waits
// on it, so the reader learns here that the agent continues with its result, or, for a
// job stopping toward cancellation, that it does not (ADR 0127).
// Legacy tasks have none of these fields and show nothing.
GridLayout {
    id: facts
    required property var task
    required property var taskBar
    readonly property var rows: task ? lines(task) : []

    function duration(ms) {
        const seconds = Math.max(0, Math.round(ms / 1000));
        if (seconds < 60)
            return seconds + "s";
        const minutes = Math.floor(seconds / 60);
        if (minutes < 60)
            return minutes + "m" + (seconds % 60 ? " " + (seconds % 60 < 10 ? "0" : "") + seconds % 60 + "s" : "");
        return Math.floor(minutes / 60) + "h" + (minutes % 60 ? " " + minutes % 60 + "m" : "");
    }
    function lines(task) {
        if (task.schema_version === undefined)
            return [];
        const result = [];
        const state = taskBar.state(task);
        const live = taskBar.live(task);
        const created = Number(task.created_at || 0);
        if (live && created > 0)
            result.push([state === "queued" ? "Queued" : "Created", duration(taskBar.now - created) + " ago" + (state === "queued" ? " · not started" : "")]);
        if (taskBar.github(task)) {
            const target = taskBar.githubTarget(task);
            if (target)
                result.push(["Watching", target.name]);
            if (live)
                // ManagedTaskRuntime::gitHubPollingMs: a pull request is also read on a GitHub event.
                result.push(["Checks", target && target.label === "GitHub pull request" ? "Every 30 s, sooner on a GitHub event" : "Every 10 s"]);
            else if (taskBar.githubOutcome(task))
                result.push(["Result", taskBar.githubLabel(task) + " " + taskBar.githubOutcome(task)]);
        }
        const timeout = Number(task.timeout_ms || 0);
        if (live && timeout > 0)
            result.push(["Timeout", duration(timeout)]);
        if (state === "stopping" && task.terminal_target === "cancelled")
            // A cancelled job's completion wake is suppressed (ADR 0127).
            result.push(["When it ends", "It ends as cancelled; the agent is not woken"]);
        else if (live && task.on_completion === "notify")
            result.push(["When it ends", "Its result is shown here; the agent is not woken"]);
        else if (live)
            result.push(["When it ends", "The agent gets its result and continues this conversation"]);
        return result;
    }

    objectName: "backgroundTaskFacts"
    visible: rows.length > 0
    columns: 2
    columnSpacing: FaifoTheme.px(8, FaifoTheme.zoom)
    rowSpacing: FaifoTheme.px(2, FaifoTheme.zoom)
    Accessible.role: Accessible.List
    Accessible.name: "Task details"

    Repeater {
        model: facts.rows.length * 2
        Text {
            required property int index
            readonly property bool name: index % 2 === 0
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: !name
            Layout.preferredWidth: name ? FaifoTheme.px(84, FaifoTheme.zoom) : -1
            text: facts.rows[Math.floor(index / 2)][name ? 0 : 1]
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: name ? FaifoTheme.t.textMuted : FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
        }
    }
}
