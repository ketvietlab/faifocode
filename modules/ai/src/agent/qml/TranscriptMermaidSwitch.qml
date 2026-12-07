import Faifo
import QtQuick
import QtQuick.Controls.Basic as Basic

// The Source | Mermaid switch of a Mermaid block. Both sides are always on show,
// so the reader sees what the block is now and what the other side is.
Rectangle {
    id: control

    // True while the block shows its diagram.
    property bool rendered: false
    signal modeRequested(bool rendered)

    implicitWidth: row.implicitWidth + 2 * FaifoTheme.px(2, FaifoTheme.zoom)
    implicitHeight: FaifoTheme.px(24, FaifoTheme.zoom)
    radius: FaifoTheme.px(5, FaifoTheme.zoom)
    color: FaifoTheme.t.panelBgSubtle
    border.color: FaifoTheme.t.panelBorder
    border.width: 1

    Row {
        id: row
        anchors.centerIn: parent
        spacing: 0
        Repeater {
            model: [{
                    "label": "Source",
                    "rendered": false
                }, {
                    "label": "Mermaid",
                    "rendered": true
                }]
            delegate: Basic.AbstractButton {
                required property var modelData
                readonly property bool current: control.rendered === modelData.rendered
                objectName: modelData.rendered ? "mermaidSwitchDiagram" : "mermaidSwitchSource"
                focusPolicy: Qt.TabFocus
                implicitWidth: label.implicitWidth + 2 * FaifoTheme.px(8, FaifoTheme.zoom)
                implicitHeight: control.height - 2 * FaifoTheme.px(2, FaifoTheme.zoom)
                checkable: false
                contentItem: Text {
                    id: label
                    text: modelData.label
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    color: parent.current ? FaifoTheme.t.textMain : FaifoTheme.t.textSecondary
                    font.family: FaifoTheme.fontFamily
                    font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
                    font.weight: parent.current ? Font.DemiBold : Font.Normal
                }
                background: Rectangle {
                    radius: FaifoTheme.px(4, FaifoTheme.zoom)
                    color: parent.current ? FaifoTheme.codeBlockRecipe(FaifoTheme.dark, FaifoTheme.zoom).background : parent.hovered ? FaifoTheme.t.surfaceHover : "transparent"
                    border.color: parent.visualFocus ? FaifoTheme.t.colorFocus : "transparent"
                }
                onClicked: if (!current)
                    control.modeRequested(modelData.rendered)
                Accessible.name: modelData.rendered ? "Show Mermaid diagram" : "Show Mermaid source"
                Accessible.checked: current
            }
        }
    }
}
