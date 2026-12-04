// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import Ket

// The sidebar's Agent Workspace | Connections switch: a segmented control of icons, drawn with
// the kit's segmented and segment recipes. The kit's KetSegmentedControl takes text only; an
// icon variant belongs in ket-qt before the app uses this.
Basic.Control {
    id: control

    // [{ id, icon, text }]: `text` is the accessible name and the tooltip.
    property var options: []
    property int currentIndex: -1
    readonly property var recipe: KetTheme.segmentedRecipe(KetTheme.dark, KetTheme.zoom)

    signal activated(int index)

    function select(index) {
        if (index < 0 || index >= options.length)
            return
        currentIndex = index
        activated(index)
    }

    padding: recipe.padding
    focusPolicy: Qt.StrongFocus
    hoverEnabled: true
    Accessible.role: Accessible.PageTabList

    Keys.onLeftPressed: select(Math.max(0, currentIndex - 1))
    Keys.onRightPressed: select(Math.min(options.length - 1, currentIndex + 1))

    contentItem: Row {
        spacing: control.recipe.spacing

        Repeater {
            model: control.options

            Item {
                id: segment
                required property int index
                required property var modelData
                readonly property bool selected: index === control.currentIndex
                readonly property var recipe: KetTheme.segmentRecipe(
                    KetTheme.dark, KetTheme.zoom, selected, area.containsMouse, control.enabled,
                    control.visualFocus && selected)

                implicitHeight: KetTheme.px(16, KetTheme.zoom) + 2 * recipe.paddingBlock + KetTheme.px(4, KetTheme.zoom)
                implicitWidth: implicitHeight + KetTheme.px(10, KetTheme.zoom)
                width: implicitWidth
                height: implicitHeight
                Accessible.role: Accessible.PageTab
                Accessible.name: modelData.text
                Accessible.selected: selected

                KetShadow {
                    anchors.fill: parent
                    visible: segment.selected
                    radius: segment.recipe.radius
                    shadowX: segment.recipe.shadowX
                    shadowY: segment.recipe.shadowY
                    shadowBlur: segment.recipe.shadowBlur
                    shadowColor: segment.recipe.shadowColor
                }

                Rectangle {
                    anchors.fill: parent
                    radius: segment.recipe.radius
                    color: segment.recipe.background
                    border.width: segment.recipe.focusRing.a > 0 ? 2 : 0
                    border.color: segment.recipe.focusRing
                }

                KetIcon {
                    anchors.centerIn: parent
                    name: segment.modelData.icon
                    box: KetTheme.px(16, KetTheme.zoom)
                    color: segment.recipe.text
                }

                MouseArea {
                    id: area
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: control.select(segment.index)
                }

                KetToolTip { visible: area.containsMouse; text: segment.modelData.text }
            }
        }
    }

    background: Rectangle {
        radius: control.recipe.radius
        color: control.recipe.background
        border.width: 1
        border.color: control.recipe.border
    }
}
