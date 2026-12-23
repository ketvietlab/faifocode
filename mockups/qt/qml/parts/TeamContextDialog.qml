// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import FaifoCodeMock.Native
import "TeamContext.js" as Context

// A team's Context… settings: when its leader and reviewers compact, and when its developers
// start a new context. The two are different things, so each has its own section. Native leaves
// a role's context to each conversation's own Auto-compact. Closing the
// dialog while it saves does not stop the save; the page reports how it ended.
FaifoDialog {
    id: dialog

    property string teamName
    property string language: "en"
    property int reviewers: 1
    // What the team has now, and whether a change to it is on its way.
    property var limits: Context.defaults()
    property bool saving: false
    // Why the last save failed; the draft is kept.
    property string failure
    readonly property var controls: ({ leader: leaderLimit, reviewer: reviewerLimit, developer: developerLimit,
                                       turns: turnsLimit, idle: idleLimit })
    readonly property var draft: ({ leader: leaderLimit.value, reviewer: reviewerLimit.value,
                                    developer: developerLimit.value, turns: turnsLimit.value, idle: idleLimit.value })
    readonly property bool valid: leaderLimit.valid && reviewerLimit.valid && developerLimit.valid
                                  && turnsLimit.valid && idleLimit.valid
    readonly property bool canSave: !saving && valid && !Context.same(draft, limits)
    signal saveRequested(var limits)

    function copy(source) { return Mock.teamText(language, source) }
    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function load(values) {
        failure = ""
        Context.order.forEach(kind => controls[kind].load(values[kind]))
    }
    function save() {
        if (!canSave)
            return
        failure = ""
        saveRequested(draft)
    }

    component Section: Column {
        id: section
        property string title
        property string caption
        width: parent.width
        spacing: dialog.px(4)
        Text {
            width: parent.width
            text: section.title
            color: FaifoTheme.t.textMain
            font.family: FaifoTheme.fontFamily
            font.pixelSize: dialog.px(14)
            font.weight: Font.DemiBold
            Accessible.role: Accessible.Heading
        }
        Text {
            width: parent.width
            text: section.caption
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily
            font.pixelSize: dialog.px(12)
            wrapMode: Text.Wrap
        }
    }
    component Rule: Rectangle { width: parent.width; height: 1; color: FaifoTheme.t.panelBorder }
    component Limit: TeamContextLimit {
        language: dialog.language
        saved: dialog.limits[kind]
        onSubmitted: dialog.save()
    }

    title: copy("Context for %1").arg(teamName)
    // A little wider than the kit's: a choice and its typed number share the control's row.
    width: parent ? Math.min(px(580), parent.width - 2 * recipe.margin) : px(580)
    onAboutToShow: if (!saving) load(limits)

    TeamDialogBody {
        id: contextBody
        objectName: "teamContextBody"
        enabled: !dialog.saving

        Section {
            title: dialog.copy("Leader and reviewers")
            caption: dialog.copy("With a limit, they compact after a successful turn that ends above it, on Codex and Claude: the conversation goes on from a summary.")
        }
        FaifoFieldRow {
            width: parent.width
            label: dialog.copy("Leader")
            error: leaderLimit.error
            help: leaderLimit.value === 0 ? dialog.copy("Native: no team limit. Each conversation's own Auto-compact applies.") : leaderLimit.range
            Limit { id: leaderLimit; objectName: "teamContext-leader"; kind: "leader"; name: dialog.copy("Context limit: %1").arg(dialog.copy("Leader")) }
        }
        FaifoFieldRow {
            width: parent.width
            label: dialog.copy("Reviewers")
            error: reviewerLimit.error
            help: dialog.reviewers === 0 ? dialog.copy("This team has no reviewer, so its leader reviews under the leader's limit. Add a reviewer to change this one.")
                : reviewerLimit.value === 0 ? dialog.copy("Native: no team limit. Each conversation's own Auto-compact applies.")
                : (reviewerLimit.custom ? reviewerLimit.range + " " : "") + dialog.copy("Only while the task it reviews is unfinished. Each task keeps its own context.")
            Limit {
                id: reviewerLimit
                objectName: "teamContext-reviewer"
                enabled: dialog.reviewers > 0
                kind: "reviewer"
                name: dialog.copy("Context limit: %1").arg(dialog.copy("Reviewers"))
            }
        }
        Rule {}
        Section {
            title: dialog.copy("Developers")
            caption: dialog.copy("The next time the team wakes a developer, it starts a new context from a summary of its task if any of these is reached. Work on another task always has its own context.")
        }
        FaifoFieldRow {
            width: parent.width
            label: dialog.copy("Context size")
            error: developerLimit.error
            help: developerLimit.value === 0 ? dialog.copy("Native: no team limit. Each conversation's own Auto-compact applies, and a limit on Turns or Rest below still counts.") : developerLimit.range
            Limit { id: developerLimit; objectName: "teamContext-developer"; kind: "developer"; name: dialog.copy("Context limit: %1").arg(dialog.copy("Developers")) }
        }
        FaifoFieldRow {
            width: parent.width
            label: dialog.copy("Turns")
            error: turnsLimit.error
            help: (turnsLimit.custom ? turnsLimit.range + " " : "") + dialog.copy("Turns taken in the same context.")
            Limit { id: turnsLimit; objectName: "teamContext-turns"; kind: "turns"; name: dialog.copy("Developer turns") }
        }
        FaifoFieldRow {
            width: parent.width
            label: dialog.copy("Rest")
            error: idleLimit.error
            help: (idleLimit.custom ? idleLimit.range + " " : "") + dialog.copy("Time since its last turn ended. Counts only when the context holds at least 50,000 tokens.")
            Limit { id: idleLimit; objectName: "teamContext-idle"; kind: "idle"; name: dialog.copy("Developer rest") }
        }
        Rule {}
        Section {
            title: dialog.copy("When it applies")
            caption: dialog.copy("Leader and reviewers: from the next turn that ends. Developers: from the next time the team wakes them. A running turn is not interrupted.")
                     + "\n" + dialog.copy("Auto-compact is set for each conversation in Model & context and run by its provider, also during a turn. With Native it is the only limit on context size.")
        }
    }
    FaifoBanner {
        objectName: "teamContextFailure"
        visible: dialog.failure !== ""
        Layout.fillWidth: true
        Layout.topMargin: dialog.px(12)
        tone: FaifoTheme.BannerTone.Danger
        title: dialog.copy("Not saved")
        message: dialog.failure
    }

    actions: [
        FaifoButton {
            objectName: "teamContextDefaults"
            text: dialog.copy("Restore defaults")
            variant: FaifoTheme.ButtonVariant.Ghost
            enabled: !dialog.saving && !Context.same(dialog.draft, Context.defaults())
            onClicked: dialog.load(Context.defaults())
        },
        FaifoButton {
            objectName: "teamContextCancel"
            text: dialog.saving ? dialog.copy("Close") : dialog.copy("Cancel")
            variant: FaifoTheme.ButtonVariant.Ghost
            onClicked: dialog.reject()
        },
        FaifoButton {
            objectName: "teamContextSave"
            text: dialog.saving ? dialog.copy("Saving…") : dialog.copy("Save")
            variant: FaifoTheme.ButtonVariant.Primary
            enabled: dialog.canSave
            onClicked: dialog.save()
        }
    ]
}
