// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// Indent guides for a FaifoFileRow: one faint line under the chevron of each folder above the
// row, so rows of one folder read as a column. Neighbouring rows join the lines. Positions
// follow the kit's file row indent (`.indent-N`: 12 at the root, then 37, 49, 61…).
Item {
    id: guides

    property int depth: 0
    readonly property var recipe: FaifoTheme.fileRowRecipe(FaifoTheme.dark, FaifoTheme.zoom, false,
                                                           false, false, true, false)

    function indent(level) {
        return level === 0 ? recipe.paddingInline : recipe.indentStart + level * recipe.indentStep
    }

    Repeater {
        model: guides.depth
        Rectangle {
            required property int index
            objectName: "indentGuide"
            x: Math.round(guides.indent(index) + guides.recipe.chevronSize / 2)
            width: 1
            height: guides.height
            color: FaifoTheme.t.textMuted
            opacity: 0.18
        }
    }
}
