// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// A checkbox with one line about it, without the card FaifoChoice draws around both.
Column {
    id: check
    property alias text: box.text
    property alias checked: box.checked
    property alias boxName: box.objectName
    property string description
    readonly property var recipe: FaifoTheme.fieldRowRecipe(FaifoTheme.dark, FaifoTheme.zoom)
    spacing: FaifoTheme.px(2, FaifoTheme.zoom)
    FaifoCheckbox {
        id: box
        // The kit pads the box; its edge belongs on the column's.
        x: -leftPadding
        width: parent.width + leftPadding
        wordWrap: true
        Accessible.description: check.description
    }
    Text {
        x: box.indicator.width + box.spacing
        width: parent.width - x
        text: check.description
        wrapMode: Text.WordWrap
        color: check.recipe.help
        font.family: FaifoTheme.fontFamily
        font.pixelSize: check.recipe.helpPixels
    }
}
