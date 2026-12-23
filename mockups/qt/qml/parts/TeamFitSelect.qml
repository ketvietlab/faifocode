// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// A FaifoSelect as wide as its widest choice, so choosing another one does not resize it.
FaifoSelect {
    id: select
    // What it is measured for; other than the model when several selects share one width.
    property var measured: model
    readonly property real fit: {
        // The metrics take the font after this first runs; reading them measures again then.
        let widest = metrics.averageCharacterWidth * 0
        for (const text of measured)
            widest = Math.max(widest, metrics.advanceWidth(text))
        return Math.ceil(widest) + leftPadding + rightPadding + FaifoTheme.px(2, FaifoTheme.zoom)
    }
    implicitWidth: fit
    // The open list also has a check mark before each choice.
    popup.width: Math.max(width, menuRecipe.minWidth, fit + FaifoTheme.px(24, FaifoTheme.zoom))
    FontMetrics { id: metrics; font: select.font }
}
