// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import FaifoCodeMock.Native

// An epic's steps in its task dialog: the owner's ordered checklist on the epic's one branch.
// Each step carries the acceptance criteria a task used to, and is done when they are all met.
// A step has no worktree, pull request or review of its own. A checkpoint review the owner
// asked for shows under the step it followed; a follow-up from review and a check on a real
// machine are marked, so the user sees why the list grew and what is left to prove.
Column {
    id: steps
    property var task: ({ steps: [] })
    property string language: "en"
    function copy(source) { return Mock.teamText(language, source) }
    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }

    readonly property var list: task.steps || []
    readonly property int done: list.filter(s => s.state === "done").length
    // The step being worked on: the first not done, while the epic is in progress or blocked.
    readonly property int current: ["doing", "blocked"].includes(task.state) ? list.findIndex(s => s.state !== "done") : -1

    spacing: px(10)

    component Line: Text {
        color: FaifoTheme.t.textMain
        font.family: FaifoTheme.fontFamily
        font.pixelSize: steps.px(13)
        wrapMode: Text.Wrap
        lineHeight: 1.3
    }

    Row {
        spacing: steps.px(8)
        Line { text: steps.copy("Steps"); font.pixelSize: steps.px(14); font.weight: Font.Medium; wrapMode: Text.NoWrap }
        Line {
            anchors.verticalCenter: parent.verticalCenter
            wrapMode: Text.NoWrap
            text: steps.done + steps.copy(" of ") + steps.list.length + steps.copy(" done") + " · "
                  + (steps.task.criteria || []).filter(c => c.done).length + steps.copy(" of ")
                  + (steps.task.criteria || []).length + steps.copy(" met")
            color: FaifoTheme.t.textSecondary
        }
    }

    // How far along the epic is, one segment per step.
    Row {
        width: parent.width
        spacing: steps.px(3)
        Repeater {
            model: steps.list
            Rectangle {
                required property var modelData
                required property int index
                width: (steps.width - (steps.list.length - 1) * steps.px(3)) / Math.max(1, steps.list.length)
                height: steps.px(4)
                radius: height / 2
                color: modelData.state === "done" ? FaifoTheme.t.success
                     : modelData.state === "blocked" ? FaifoTheme.t.warning
                     : index === steps.current ? FaifoTheme.t.accent
                     : FaifoTheme.t.panelBorder
            }
        }
    }

    Repeater {
        model: steps.list
        Column {
            id: stepRow
            required property var modelData
            required property int index
            readonly property bool isCurrent: index === steps.current
            readonly property bool hasCriteria: (modelData.criteria || []).length > 0
            // Only the step in progress shows its criteria at first; the others open on a click.
            property bool open: isCurrent
            width: steps.width
            spacing: steps.px(6)

            RowLayout {
                width: parent.width
                spacing: steps.px(10)
                Accessible.role: Accessible.Button
                Accessible.name: stepRow.modelData.text + ", " + (stepRow.open ? steps.copy("Hide criteria") : steps.copy("Show criteria"))
                Accessible.onPressAction: stepRow.open = !stepRow.open
                TapHandler { enabled: stepRow.hasCriteria; onTapped: stepRow.open = !stepRow.open }
                HoverHandler { enabled: stepRow.hasCriteria; cursorShape: Qt.PointingHandCursor }
                Item {
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: steps.px(2)
                    Layout.preferredWidth: steps.px(16)
                    Layout.preferredHeight: steps.px(16)
                    FaifoIcon {
                        anchors.centerIn: parent
                        visible: !stepRow.isCurrent || stepRow.modelData.state === "blocked"
                        name: stepRow.modelData.state === "done" ? "check"
                            : stepRow.modelData.state === "blocked" ? "clock" : "circle"
                        box: steps.px(14)
                        color: stepRow.modelData.state === "done" ? FaifoTheme.t.success
                             : stepRow.modelData.state === "blocked" ? FaifoTheme.t.warning
                             : FaifoTheme.t.textMuted
                    }
                    // The step the owner is on.
                    Rectangle {
                        anchors.centerIn: parent
                        visible: stepRow.isCurrent && stepRow.modelData.state !== "blocked"
                        width: steps.px(10); height: width; radius: width / 2
                        color: FaifoTheme.t.accent
                    }
                }
                Line {
                    Layout.preferredWidth: steps.px(18)
                    Layout.alignment: Qt.AlignTop
                    text: String(stepRow.index + 1)
                    color: FaifoTheme.t.textMuted
                    font.family: FaifoTheme.monoFontFamily
                    font.pixelSize: steps.px(12)
                    wrapMode: Text.NoWrap
                }
                Column {
                    Layout.fillWidth: true
                    spacing: steps.px(4)
                    Line {
                        width: parent.width
                        text: stepRow.modelData.text
                        font.weight: stepRow.isCurrent ? Font.Medium : Font.Normal
                        color: stepRow.modelData.state === "done" ? FaifoTheme.t.textSecondary : FaifoTheme.t.textMain
                    }
                    Flow {
                        width: parent.width
                        spacing: steps.px(6)
                        visible: !!stepRow.modelData.kind || !!stepRow.modelData.waits || stepRow.isCurrent
                        FaifoBadge {
                            visible: stepRow.isCurrent && stepRow.modelData.state !== "blocked"
                            text: steps.copy("Now")
                            tone: FaifoTheme.BadgeTone.Accent
                        }
                        FaifoBadge {
                            visible: stepRow.modelData.kind === "follow_up"
                            text: steps.copy("Follow-up")
                            tone: FaifoTheme.BadgeTone.Info
                        }
                        FaifoBadge {
                            visible: stepRow.modelData.kind === "verify"
                            text: steps.copy("Verification")
                        }
                        FaifoBadge {
                            visible: !!stepRow.modelData.waits
                            text: steps.copy("Waits for ") + (stepRow.modelData.waits || "")
                            tone: FaifoTheme.BadgeTone.Warning
                        }
                        Line {
                            visible: !!stepRow.modelData.from
                            height: steps.px(20)
                            verticalAlignment: Text.AlignVCenter
                            wrapMode: Text.NoWrap
                            text: stepRow.modelData.from || ""
                            color: FaifoTheme.t.textMuted
                            font.pixelSize: steps.px(12)
                        }
                    }
                    // The step's acceptance criteria, as a task had them.
                    Repeater {
                        model: stepRow.open ? stepRow.modelData.criteria || [] : []
                        Row {
                            required property var modelData
                            spacing: steps.px(8)
                            FaifoIcon {
                                y: steps.px(2)
                                name: modelData.done ? "check" : "circle"
                                box: steps.px(12)
                                color: modelData.done ? FaifoTheme.t.success : FaifoTheme.t.textMuted
                                Accessible.name: modelData.done ? steps.copy("Met") : steps.copy("Not met yet")
                            }
                            Line {
                                width: stepRow.width - steps.px(100)
                                text: modelData.text
                                color: FaifoTheme.t.textSecondary
                                font.pixelSize: steps.px(12)
                            }
                        }
                    }
                }
                Line {
                    Layout.alignment: Qt.AlignTop
                    readonly property var criteria: stepRow.modelData.criteria || []
                    visible: criteria.length > 0
                    text: criteria.filter(c => c.done).length + "/" + criteria.length
                    wrapMode: Text.NoWrap
                    color: FaifoTheme.t.textMuted
                    font.pixelSize: steps.px(12)
                }
                Line {
                    Layout.alignment: Qt.AlignTop
                    visible: !!stepRow.modelData.commit
                    text: stepRow.modelData.commit || ""
                    wrapMode: Text.NoWrap
                    color: FaifoTheme.t.textMuted
                    font.family: FaifoTheme.monoFontFamily
                    font.pixelSize: steps.px(12)
                }
                FaifoIcon {
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: steps.px(2)
                    opacity: stepRow.hasCriteria ? 1 : 0
                    name: stepRow.open ? "chevron-down" : "chevron-right"
                    box: steps.px(14)
                    color: FaifoTheme.t.textMuted
                }
            }

            // A checkpoint review after this step.
            Rectangle {
                visible: !!stepRow.modelData.review
                x: steps.px(44)
                width: parent.width - x
                height: checkpoint.implicitHeight + steps.px(12)
                radius: steps.px(6)
                color: Qt.alpha(FaifoTheme.t.success, 0.08)
                border.color: Qt.alpha(FaifoTheme.t.success, 0.35)
                Row {
                    id: checkpoint
                    anchors.verticalCenter: parent.verticalCenter
                    x: steps.px(10)
                    spacing: steps.px(8)
                    FaifoIcon { anchors.verticalCenter: parent.verticalCenter; name: "shield"; box: steps.px(13); color: FaifoTheme.t.success }
                    Line {
                        wrapMode: Text.NoWrap
                        text: stepRow.modelData.review || ""
                        color: FaifoTheme.t.textSecondary
                        font.pixelSize: steps.px(12)
                    }
                }
            }
        }
    }

    Row {
        spacing: steps.px(8)
        FaifoIcon { y: steps.px(2); name: "branch"; box: steps.px(13); color: FaifoTheme.t.textMuted }
        Line {
            width: steps.width - steps.px(21)
            text: steps.copy("The owner works through these on one branch and one pull request. Only the leader changes a step's criteria; the reviewer checks every step against them, once when the steps are done or earlier at a checkpoint the owner asks for.")
            color: FaifoTheme.t.textMuted
            font.pixelSize: steps.px(12)
        }
    }
}
