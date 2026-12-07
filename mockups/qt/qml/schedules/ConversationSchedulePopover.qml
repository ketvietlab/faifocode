// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Faifo
import "ScheduleRules.js" as Rules

FaifoPopover {
    id: popup
    parent: Basic.Overlay.overlay
    property int mode: 0
    property bool more: false
    property bool tried: false
    property var applied: null
    readonly property var draft: Object.assign({}, repeatFields.draft, {
        mode: mode, rule: mode === 1 ? 0 : Math.max(1, repeatFields.selection),
        date: timeFields.date, time: mode === 1 ? timeFields.time : repeatFields.time,
        zone: mode === 1 ? timeFields.zone : repeatFields.zone,
        newConversation: newEachRun.checked, busy: busyPicker.currentIndex, missed: missedPicker.currentIndex
    })
    readonly property string problem: mode === 0 ? "" : Rules.error(Object.assign({}, draft, { name: "Schedule", prompt: "First message" }))
    signal configured(var plan)
    title: "Schedule first message"
    width: Math.min(FaifoTheme.px(480, FaifoTheme.zoom), parent ? parent.width - FaifoTheme.px(24, FaifoTheme.zoom) : FaifoTheme.px(480, FaifoTheme.zoom))
    function prepare(plan) {
        applied = plan
        // No applied draft always starts at Send now, regardless of the last preview.
        mode = plan ? plan.mode : 0; tried = false; more = false
        timeFields.reset(); timeFields.scheduled = true; repeatFields.reset(); repeatFields.selection = 1
        if (plan) { timeFields.date = plan.date; timeFields.time = plan.time; repeatFields.selection = plan.rule || 1; repeatFields.time = plan.time; repeatFields.days = plan.days || [1,2,3,4,5]; repeatFields.hours = plan.hours || "4"; timeFields.setZone(plan.zone); repeatFields.setZone(plan.zone) }
        busyPicker.currentIndex = plan ? plan.busy : 0; missedPicker.currentIndex = plan ? plan.missed : 0
        newEachRun.checked = plan ? !!plan.newConversation : false
    }
    readonly property point anchorCorner: {
        if (!anchorItem || !parent) return Qt.point(0, 0)
        for (let item = anchorItem; item; item = item.parent) { item.x; item.y; item.width; item.height; item.scale; item.rotation }
        return parent.mapFromItem(anchorItem, anchorItem.width, 0)
    }
    onAnchorCornerChanged: if (visible) place()
    function place() {
        if (!anchorItem || !parent) return
        x = Math.max(FaifoTheme.px(8, FaifoTheme.zoom), Math.min(parent.width - width - FaifoTheme.px(8, FaifoTheme.zoom), anchorCorner.x - width))
        y = Math.max(FaifoTheme.px(8, FaifoTheme.zoom), anchorCorner.y - height - recipe.offset)
    }
    function geometryVisible() { return visible && parent && x >= 0 && y >= 0 && x + width <= parent.width + 1 && y + height <= parent.height + 1 }
    function sendNowSelected() { return mode === 0 && !atFields.visible && !repeatSection.visible }
    function preview(kind) {
        mode = kind === "at" ? 1 : 2; repeatFields.selection = 1
        if (kind === "weekly") repeatFields.selection = 3
        more = kind === "more"
    }
    function apply() {
        tried = true
        if (problem) return false
        configured(mode === 0 ? null : draft); close(); return true
    }
    Flickable {
        id: scroll
        width: parent.width
        height: Math.min(contentHeight, Math.max(FaifoTheme.px(180, FaifoTheme.zoom), (popup.parent ? popup.parent.height : 900) - FaifoTheme.px(210, FaifoTheme.zoom)))
        contentHeight: fields.implicitHeight; clip: true; boundsBehavior: Flickable.StopAtBounds
        Basic.ScrollBar.vertical: Basic.ScrollBar {}
        Column {
            id: fields
            width: scroll.width - FaifoTheme.px(12, FaifoTheme.zoom); spacing: FaifoTheme.px(10, FaifoTheme.zoom)
            FaifoRadio { text: "Send now"; checked: popup.mode === 0; onClicked: popup.mode = 0 }
            FaifoRadio { text: "At a time"; checked: popup.mode === 1; onClicked: popup.mode = 1 }
            Column {
                id: atFields
                visible: popup.mode === 1; width: parent.width; spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                // Reuse the same date/time validation and presets as scheduled team start.
                TeamStartFields { id: timeFields; width: parent.width; showStartChoice: false; startHint: "The first message will be sent at "; scheduled: true; tried: popup.tried }
            }
            FaifoRadio { text: "Repeat"; checked: popup.mode === 2; onClicked: popup.mode = 2 }
            Column {
                id: repeatSection
                width: parent.width; visible: popup.mode === 2; spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                ScheduleRepeatFields { id: repeatFields; width: parent.width; allowOff: false; selection: 1 }
                FaifoCheckbox { id: newEachRun; text: "New conversation each run" }
            }
            FaifoButton { visible: popup.mode > 0; text: popup.more ? "Less" : "More"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: popup.more = !popup.more }
            Column {
                width: parent.width; visible: popup.more && popup.mode > 0; spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                FaifoFieldRow { width: parent.width; label: "When busy"; FaifoSelect { id: busyPicker; width: parent.width; model: ["Queue until finished", "Skip this run"] } }
                FaifoFieldRow { width: parent.width; label: "When missed"; FaifoSelect { id: missedPicker; width: parent.width; model: ["Catch up once when the computer wakes", "Skip"] } }
            }
            ScheduleText { width: parent.width; visible: popup.tried && text !== ""; text: popup.problem; color: FaifoTheme.t.danger; Accessible.role: Accessible.AlertMessage }
        }
    }
    footer: [
        FaifoButton { text: "Cancel"; variant: FaifoTheme.ButtonVariant.Ghost; onClicked: popup.close() },
        FaifoButton { text: popup.mode === 0 ? "Use Send now" : "Set schedule"; variant: FaifoTheme.ButtonVariant.Primary; onClicked: popup.apply() }
    ]
}
