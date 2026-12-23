// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo

// The columns of a team form: four, two or one of equal width, as many as fit. A cell sets
// `Layout.preferredWidth: grid.span(n)` and `Layout.columnSpan: grid.cells(n)`; a grid inside
// a cell of two columns lines up with the columns around it.
GridLayout {
    id: grid
    property int most: 4
    function px(value) { return FaifoTheme.px(value, FaifoTheme.zoom) }
    function cells(count) { return Math.min(count, columns) }
    function span(count) {
        const column = (width - (columns - 1) * columnSpacing) / columns
        return Math.floor(cells(count) * column + (cells(count) - 1) * columnSpacing)
    }
    columns: Math.min(most, width >= px(760) ? 4 : width >= px(360) ? 2 : 1)
    columnSpacing: px(16)
    rowSpacing: px(14)
}
