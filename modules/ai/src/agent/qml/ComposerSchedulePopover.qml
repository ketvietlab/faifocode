import Faifo
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts

// New-conversation clock. Send now is the default until the user sets a time or a repeat.
FaifoPopover {
    id: popup
    objectName: "scheduleFirstMessage"
    property var bridge: null
    property bool more: false
    title: "Schedule first message"
    width: Math.min(FaifoTheme.px(480, FaifoTheme.zoom), parent ? parent.width - FaifoTheme.px(24, FaifoTheme.zoom) : FaifoTheme.px(480, FaifoTheme.zoom))
    padding: FaifoTheme.px(16, FaifoTheme.zoom)
    modal: true
    focus: true
    closePolicy: Basic.Popup.CloseOnEscape | Basic.Popup.CloseOnPressOutside

    function bindIndex(control, read) {
        control.currentIndex = Qt.binding(read)
    }

    onOpened: {
        more = false
        if (bridge && !bridge.scheduleSet)
            bridge.mode = 0
        bindIndex(repeatPicker, () => bridge ? bridge.repeatIndex : 0)
        bindIndex(atZone, () => bridge ? bridge.zoneIndex : 0)
        bindIndex(repeatZone, () => bridge ? bridge.zoneIndex : 0)
        bindIndex(busyPicker, () => bridge ? bridge.busyIndex : 0)
        bindIndex(missedPicker, () => bridge ? bridge.missedIndex : 0)
    }

    Flickable {
        id: scroll
        width: parent.width
        height: Math.min(contentHeight, Math.max(FaifoTheme.px(180, FaifoTheme.zoom), (popup.parent ? popup.parent.height : 900) - FaifoTheme.px(210, FaifoTheme.zoom)))
        contentHeight: fields.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        Basic.ScrollBar.vertical: Basic.ScrollBar {}

        Column {
            id: fields
            width: scroll.width
            spacing: FaifoTheme.px(10, FaifoTheme.zoom)

            FaifoRadio {
                objectName: "scheduleSendNow"
                text: "Send now"
                checked: bridge && bridge.mode === 0
                onClicked: if (bridge) bridge.mode = 0
            }
            FaifoRadio {
                text: "At a time"
                checked: bridge && bridge.mode === 1
                onClicked: if (bridge) bridge.mode = 1
            }
            Column {
                visible: bridge && bridge.mode === 1
                width: parent.width
                spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                Flow {
                    width: parent.width
                    spacing: FaifoTheme.px(6, FaifoTheme.zoom)
                    FaifoButton {
                        text: "Tonight at 22:00"
                        onClicked: if (bridge) bridge.applyPreset("tonight")
                    }
                    FaifoButton {
                        text: "Tomorrow at 08:00"
                        onClicked: if (bridge) bridge.applyPreset("tomorrow")
                    }
                    FaifoButton {
                        text: "Custom"
                        onClicked: dateField.forceActiveFocus()
                    }
                }
                FaifoFieldRow {
                    width: parent.width
                    label: "Date"
                    help: "YYYY-MM-DD"
                    FaifoTextField {
                        id: dateField
                        objectName: "scheduleDate"
                        width: parent.width
                        text: bridge ? bridge.date : ""
                        onEditingFinished: if (bridge) bridge.date = text
                    }
                }
                FaifoFieldRow {
                    width: parent.width
                    label: "Time"
                    FaifoTextField {
                        objectName: "scheduleTime"
                        width: parent.width
                        text: bridge ? bridge.time : ""
                        onEditingFinished: if (bridge) bridge.time = text
                    }
                }
                FaifoFieldRow {
                    width: parent.width
                    label: "Time zone"
                    FaifoSelect {
                        id: atZone
                        objectName: "scheduleZone"
                        width: parent.width
                        model: bridge ? bridge.zones : []
                        onActivated: index => { if (bridge) bridge.zoneIndex = index }
                    }
                }
                Text {
                    width: parent.width
                    text: bridge ? bridge.atTimeHint : ""
                    wrapMode: Text.Wrap
                    color: FaifoTheme.t.textSecondary
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.px(12, FaifoTheme.zoom)
                }
            }
            FaifoRadio {
                text: "Repeat"
                checked: bridge && bridge.mode === 2
                onClicked: if (bridge) bridge.mode = 2
            }
            Column {
                visible: bridge && bridge.mode === 2
                width: parent.width
                spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                FaifoFieldRow {
                    width: parent.width
                    label: "Repeat"
                    FaifoSelect {
                        id: repeatPicker
                        objectName: "scheduleRepeat"
                        width: parent.width
                        model: ["Every day", "Weekdays", "Weekly", "Every N hours"]
                        onActivated: index => { if (bridge) bridge.repeatIndex = index }
                    }
                }
                Flow {
                    visible: bridge && bridge.repeatKind === "weekly"
                    width: parent.width
                    spacing: FaifoTheme.px(4, FaifoTheme.zoom)
                    Repeater {
                        model: [
                            { key: "mon", label: "Mon" },
                            { key: "tue", label: "Tue" },
                            { key: "wed", label: "Wed" },
                            { key: "thu", label: "Thu" },
                            { key: "fri", label: "Fri" },
                            { key: "sat", label: "Sat" },
                            { key: "sun", label: "Sun" }
                        ]
                        FaifoButton {
                            required property var modelData
                            text: modelData.label
                            variant: bridge && bridge.weekDays.indexOf(modelData.key) >= 0
                                      ? FaifoTheme.ButtonVariant.Primary
                                      : FaifoTheme.ButtonVariant.Secondary
                            onClicked: {
                                if (!bridge)
                                    return
                                const days = bridge.weekDays.slice()
                                const at = days.indexOf(modelData.key)
                                if (at < 0)
                                    days.push(modelData.key)
                                else
                                    days.splice(at, 1)
                                bridge.weekDays = days
                            }
                        }
                    }
                }
                FaifoFieldRow {
                    width: parent.width
                    visible: bridge && bridge.repeatKind === "interval"
                    label: "Every N hours"
                    FaifoTextField {
                        width: parent.width
                        text: bridge ? String(bridge.everyHours) : "4"
                        onEditingFinished: if (bridge) bridge.everyHours = parseInt(text, 10) || 0
                    }
                }
                FaifoFieldRow {
                    width: parent.width
                    visible: bridge && bridge.repeatKind === "interval"
                    label: "Anchor date"
                    FaifoTextField {
                        width: parent.width
                        text: bridge ? bridge.date : ""
                        onEditingFinished: if (bridge) bridge.date = text
                    }
                }
                FaifoFieldRow {
                    width: parent.width
                    label: "Time"
                    FaifoTextField {
                        width: parent.width
                        text: bridge ? bridge.time : ""
                        onEditingFinished: if (bridge) bridge.time = text
                    }
                }
                FaifoFieldRow {
                    width: parent.width
                    label: "Time zone"
                    FaifoSelect {
                        id: repeatZone
                        width: parent.width
                        model: bridge ? bridge.zones : []
                        onActivated: index => { if (bridge) bridge.zoneIndex = index }
                    }
                }
                FaifoCheckbox {
                    text: "New conversation each run"
                    checked: bridge && bridge.newEachRun
                    onToggled: if (bridge) bridge.newEachRun = checked
                }
                Text {
                    width: parent.width
                    text: bridge ? bridge.liveSummary : ""
                    wrapMode: Text.Wrap
                    color: FaifoTheme.t.accentText
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.px(12, FaifoTheme.zoom)
                }
            }
            FaifoButton {
                visible: bridge && bridge.mode > 0
                text: popup.more ? "Less" : "More"
                variant: FaifoTheme.ButtonVariant.Ghost
                onClicked: popup.more = !popup.more
            }
            Column {
                visible: popup.more && bridge && bridge.mode > 0
                width: parent.width
                spacing: FaifoTheme.px(8, FaifoTheme.zoom)
                FaifoFieldRow {
                    width: parent.width
                    label: "When busy"
                    FaifoSelect {
                        id: busyPicker
                        width: parent.width
                        model: ["Queue until finished", "Skip this run"]
                        onActivated: index => { if (bridge) bridge.busyIndex = index }
                    }
                }
                FaifoFieldRow {
                    width: parent.width
                    label: "When missed"
                    FaifoSelect {
                        id: missedPicker
                        width: parent.width
                        model: ["Catch up once when the computer wakes", "Skip"]
                        onActivated: index => { if (bridge) bridge.missedIndex = index }
                    }
                }
            }
            Text {
                visible: text.length > 0
                width: parent.width
                text: bridge ? bridge.lastError : ""
                wrapMode: Text.Wrap
                color: FaifoTheme.t.danger
                font.family: FaifoTheme.fontFamily
                font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
            }
        }
    }

    footer: [
        FaifoButton {
            text: "Cancel"
            variant: FaifoTheme.ButtonVariant.Ghost
            onClicked: popup.close()
        },
        FaifoButton {
            objectName: "scheduleApply"
            text: bridge && bridge.mode === 0 ? "Use Send now" : "Set schedule"
            variant: FaifoTheme.ButtonVariant.Primary
            onClicked: {
                if (bridge && bridge.apply())
                    popup.close()
            }
        }
    ]
}
