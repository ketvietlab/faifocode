// SPDX-License-Identifier: MPL-2.0
.pragma library

// The branding data: the lockup (BrandLockup.qml) draws from it, and the Brand screen lists
// it for copying. The product is being renamed from ketPlus to FaifoCode; the mark is unchanged.
var name = "FaifoCode"
var editions = { lite: "FaifoCode", pro: "FaifoCode Pro" }
var previousName = "ketPlus"

// The wordmark: the first part in the text colour, the second in the accent.
var wordmark = {
    parts: ["Faifo", "Code"],
    font: "Porto Faifo Sans",
    weight: 700,
    letterSpacing: -0.015,  // of the wordmark size
    markScale: 1.45,        // mark height, times the wordmark size
    markGap: 0.12,          // space after the mark, times the mark height
    badge: { text: "Pro", textScale: 0.6, border: 1.5, radius: 0.25, gap: 0.3 }
}

// Colours of the lockup, light and dark. The accent is the kit's accent-text token; in the
// app the text is the theme's main text colour, and these are the Brand screen's specimens.
var colours = [
    { id: "accent", label: "Accent (Code, Pro badge)", light: "#1238DB", dark: "#9EB5FF" },
    { id: "text", label: "Wordmark text (Faifo)", light: "#202024", dark: "#F5F5F7" },
    { id: "background", label: "Specimen background", light: "#FFFFFF", dark: "#17171C" }
]

// The mark, unchanged by the rename. Trademark, all rights reserved (TRADEMARKS.md).
var markAssets = [
    { file: "assets/ketplus-mark-v2.png", size: "1024 × 1024" },
    { file: "assets/ketplus-mark-v2-128.png", size: "128 × 128" },
    { file: "assets/ketplus-mark-v2-64.png", size: "64 × 64" }
]
var markSource = "qrc:/qt/qml/KetPlusMock/assets/ketplus-mark-v2.png"
var rights = "The mark, its derivatives and the lockups are trademarks, all rights reserved; " +
             "no licence is granted. The CC BY 4.0 text in assets/ covers the Két Symbol only."

function asJson() {
    return JSON.stringify({
        name: name, editions: editions, previousName: previousName, wordmark: wordmark,
        colours: colours, markAssets: markAssets, rights: rights
    }, null, 2)
}
