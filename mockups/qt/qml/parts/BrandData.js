// SPDX-License-Identifier: MPL-2.0
.pragma library

// The branding data: the logo (BrandLockup.qml) draws from it, and the Brand screen lists it
// for copying.
var name = "FaifoCode"
var editions = { lite: "FaifoCode", pro: "FaifoCode Pro" }

// The logo is one drawn word with no mark: the letters of the FaifoApp logo, whose bridge is the
// bar of the e. It fills a box `boxScale` times the size of the type it stands beside.
var logo = { width: 446.64, height: 101, boxScale: 1.45 }
var logoAssets = [
    { file: "core/assets/brand/faifocode-logo-light.svg", ground: "Light grounds" },
    { file: "core/assets/brand/faifocode-logo-dark.svg", ground: "Dark grounds" }
]
function logoSource(dark) {
    return "qrc:/qt/qml/FaifoCodeMock/assets/faifocode-logo-" + (dark ? "dark" : "light") + ".svg"
}

// Colours of the drawing, light and dark, and the grounds of the Brand screen's specimens.
var colours = [
    { id: "ink", label: "Faifo", light: "#020C57", dark: "#FFFFFF" },
    { id: "accent", label: "Code", light: "#003BEC", dark: "#3563FF" },
    { id: "bridge", label: "Bridge in the e", light: "#3F8BFC", dark: "#01C6FC" },
    { id: "background", label: "Specimen background", light: "#FFFFFF", dark: "#17171C" }
]

// The application icon: two angle brackets that lean like the F of the logo, and its bridge
// between them. It stands beside no logo. Trademark, all rights reserved (TRADEMARKS.md).
var iconAssets = [
    { file: "assets/brand/faifocode-icon.svg", use: "64 px and more" },
    { file: "assets/brand/faifocode-icon-small.svg", use: "Less than 64 px" },
    { file: "assets/brand/faifocode-icon-dark.svg", use: "iOS, dark" },
    { file: "assets/brand/faifocode-icon-tinted.svg", use: "iOS, tinted" }
]
var rights = "The logo, the icon and their derivatives are trademarks, all rights reserved; " +
             "no licence is granted."

function asJson() {
    return JSON.stringify({
        name: name, editions: editions, logo: logo, logoAssets: logoAssets,
        colours: colours, iconAssets: iconAssets, rights: rights
    }, null, 2)
}
