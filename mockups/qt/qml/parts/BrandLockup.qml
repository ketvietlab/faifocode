// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo
import "BrandData.js" as Brand

// The FaifoCode logo: one drawn word. `size` is the pixel size of the type it stands beside,
// including the caller's zoom. The drawings and the proportions come from BrandData.js, which
// the Brand screen lists.
Item {
    id: lockup
    property real size: 17
    property bool dark: FaifoTheme.dark
    implicitWidth: implicitHeight * Brand.logo.width / Brand.logo.height
    implicitHeight: size * Brand.logo.boxScale
    Accessible.role: Accessible.StaticText
    Accessible.name: Brand.name

    Image {
        anchors.fill: parent
        source: Brand.logoSource(lockup.dark)
        // Drawn at the screen's own pixels, so the thin bridge in the e stays sharp.
        sourceSize: Qt.size(Math.ceil(lockup.implicitWidth * Screen.devicePixelRatio),
                            Math.ceil(lockup.implicitHeight * Screen.devicePixelRatio))
        fillMode: Image.PreserveAspectFit
        Accessible.ignored: true
    }
}
