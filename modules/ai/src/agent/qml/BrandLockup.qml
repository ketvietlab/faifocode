// SPDX-License-Identifier: MPL-2.0
import Faifo
import QtQuick

// The FaifoCode logo: one drawn word, in the colours of the theme.
// `size` is the pixel size of the type it stands beside, including the caller's zoom; the logo
// fills a box 1.45 times as high, like the widget core/src/ui/BrandLockup.
Item {
    id: lockup
    property real size: 17
    readonly property string productName: "FaifoCode"
    readonly property real aspect: 446.64 / 101 // the drawing's view box
    implicitWidth: implicitHeight * aspect
    implicitHeight: size * 1.45
    Accessible.role: Accessible.StaticText
    Accessible.name: productName

    Image {
        objectName: "brandLockupWord"
        anchors.fill: parent
        source: "qrc:/agent/brand/faifocode-logo-" + (FaifoTheme.dark ? "dark" : "light") + ".svg"
        // Drawn at the screen's own pixels, so the thin bridge in the e stays sharp.
        sourceSize: Qt.size(Math.ceil(lockup.implicitWidth * Screen.devicePixelRatio),
                            Math.ceil(lockup.implicitHeight * Screen.devicePixelRatio))
        fillMode: Image.PreserveAspectFit
        smooth: true
        Accessible.ignored: true
    }
}
