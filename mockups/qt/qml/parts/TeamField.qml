// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// One cell of a team form's grid: the label above the control, then one line of help or the
// error in its place. Unlike FaifoFieldRow it leaves the control its own width, so a number
// gets a box for a number. `more` is what few people need, behind the label's info button.
Column {
    id: cell

    property string label
    property string help
    property string error
    property string more
    property string moreName
    default property alias control: slot.data
    readonly property var recipe: FaifoTheme.fieldRowRecipe(FaifoTheme.dark, FaifoTheme.zoom)
    readonly property real controlHeight: FaifoTheme.fieldRecipe(FaifoTheme.dark, FaifoTheme.zoom, false, false, true, false).height

    spacing: recipe.helpGap

    Item {
        width: parent.width
        height: title.height
        Text {
            id: title
            objectName: "teamFieldLabel"
            width: Math.min(implicitWidth, parent.width - (info.visible ? info.width + cell.spacing : 0))
            text: cell.label
            wrapMode: Text.WordWrap
            color: cell.recipe.label
            font.family: FaifoTheme.fontFamily
            font.pixelSize: cell.recipe.labelPixels
        }
        TeamInfoButton {
            id: info
            objectName: cell.objectName !== "" ? cell.objectName + "Info" : ""
            visible: cell.more !== ""
            x: title.width + cell.spacing
            anchors.verticalCenter: title.verticalCenter
            text: cell.moreName
            info: cell.more
        }
    }
    Item {
        id: slot
        width: parent.width
        // One height for every short control, so the help lines beside each other line up.
        readonly property real content: children.length ? children[0].height : 0
        height: content > cell.controlHeight + 4 ? content : cell.controlHeight
    }
    Text {
        width: parent.width
        visible: text !== ""
        text: cell.error !== "" ? cell.error : cell.help
        wrapMode: Text.WordWrap
        color: cell.error !== "" ? cell.recipe.error : cell.recipe.help
        font.family: FaifoTheme.fontFamily
        font.pixelSize: cell.recipe.helpPixels
        Accessible.role: cell.error !== "" ? Accessible.AlertMessage : Accessible.StaticText
        Accessible.name: text
    }
}
