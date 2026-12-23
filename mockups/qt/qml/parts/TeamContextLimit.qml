// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import FaifoCodeMock.Native
import "TeamContext.js" as Context

// One context limit: a few usual values, Native or Off, or a number typed beside the choice.
// Both controls keep the width their content needs, and every context size has the same one.
Item {
    id: limit

    property string kind: "leader"
    property string name
    property string language: "en"
    // What the team has now; load() starts a draft from it.
    property int saved: rules.standard
    readonly property var rules: Context.kinds[kind]
    readonly property bool custom: choice.currentIndex === rules.choices.length
    // The draft: 0 is the Native or Off choice, -1 is not a usable number.
    readonly property int value: custom ? Context.parse(field.text) : rules.choices[Math.max(0, choice.currentIndex)]
    readonly property bool valid: Context.valid(kind, value, saved)
    // An unfinished number is not an error yet: it shows after a pause, on leaving the field,
    // or when the form is submitted.
    property bool checked: false
    readonly property string error: checked && !valid ? Context.error(copy, kind) : ""
    readonly property string range: custom ? Context.range(copy, kind) : ""
    // Enter in the number field.
    signal submitted()

    function copy(source) { return Mock.teamText(language, source) }
    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function load(value) {
        pause.stop()
        checked = false
        const listed = rules.choices.indexOf(value)
        field.text = Context.grouped(value > 0 ? value : rules.suggested)
        choice.currentIndex = listed >= 0 ? listed : rules.choices.length
    }
    // Chooses Custom… and types `text`, as a user would (review captures).
    function enter(text) {
        choice.currentIndex = rules.choices.length
        field.text = text
        checked = true
    }

    readonly property real fieldWidth: px(Context.sized(kind) ? 96 : 72)
    implicitWidth: choice.fit + px(8) + fieldWidth
    implicitHeight: choice.implicitHeight
    onValidChanged: if (valid) checked = false

    Timer { id: pause; interval: 700; onTriggered: limit.checked = true }

    RowLayout {
        width: Math.min(parent.width, choice.fit + (limit.custom ? spacing + limit.fieldWidth : 0))
        height: parent.height
        spacing: limit.px(8)

        TeamFitSelect {
            id: choice
            property bool picked: false
            objectName: limit.objectName + "Choice"
            Layout.fillWidth: true
            Accessible.name: limit.name
            model: Context.labels(limit.copy, limit.kind)
            measured: Context.labels(limit.copy, Context.sized(limit.kind) ? "leader" : limit.kind)
            onActivated: index => {
                pause.stop()
                limit.checked = false
                picked = true
                // A number typed before stays; otherwise the field starts from what the team has.
                if (index === limit.rules.choices.length && Context.parse(field.text) < 0)
                    field.text = Context.grouped(limit.saved > 0 ? limit.saved : limit.rules.suggested)
            }
            // Choosing Custom… from the open list goes on to the number. Arrow keys on the closed
            // control only change the value, so they leave the focus where it is.
            Connections {
                target: choice.popup
                function onOpened() { choice.picked = false }
                function onClosed() {
                    if (choice.picked && limit.custom)
                        Qt.callLater(() => { field.forceActiveFocus(Qt.TabFocusReason); field.selectAll() })
                }
            }
        }
        FaifoTextField {
            id: field
            objectName: limit.objectName + "Field"
            visible: limit.custom
            Layout.preferredWidth: limit.fieldWidth
            Accessible.name: limit.copy("%1, custom value").arg(limit.name)
            Accessible.description: limit.error !== "" ? limit.error : limit.range
            inputMethodHints: Qt.ImhDigitsOnly
            maximumLength: 11
            invalid: limit.error !== ""
            onTextEdited: pause.restart()
            onEditingFinished: {
                pause.stop()
                limit.checked = !limit.valid
                if (limit.valid)
                    text = Context.grouped(limit.value)
            }
            onAccepted: limit.submitted()
        }
    }
}
