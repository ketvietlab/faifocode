// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Layouts
import Faifo

// A failure/skip notification composed from the kit toast and its public content slot.
FaifoToast {
    id: toast
    property string scheduleId: "ci"
    signal openRequested(string id)
    contentItem: RowLayout {
        spacing: FaifoTheme.px(8, FaifoTheme.zoom)
        Accessible.role: Accessible.AlertMessage
        Accessible.name: toast.text
        FaifoIcon { name: "error"; box: FaifoTheme.px(16, FaifoTheme.zoom); color: toast.recipe.text }
        Text {
            Layout.maximumWidth: Math.max(FaifoTheme.px(180, FaifoTheme.zoom), Math.min(FaifoTheme.px(650, FaifoTheme.zoom), (toast.parent ? toast.parent.width : 900) - FaifoTheme.px(220, FaifoTheme.zoom)))
            text: toast.text; wrapMode: Text.Wrap
            color: toast.recipe.text; font.family: FaifoTheme.fontFamily; font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
        }
        FaifoButton { text: "Open schedule"; onClicked: { toast.close(); toast.openRequested(toast.scheduleId) } }
    }
}
