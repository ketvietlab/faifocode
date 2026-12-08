// SPDX-License-Identifier: MPL-2.0
import QtQuick
import QtQuick.Controls.Basic as Basic
import QtQuick.Shapes
import QtQuick.Layouts
import Faifo
import FaifoCodeMock
import FaifoCodeMock.Native
import "../parts/BrandData.js" as Brand

Basic.ScrollView {
    id: screen
    clip: true
    contentWidth: availableWidth
    ColumnLayout {
        width: screen.availableWidth
        spacing: 0
        Repeater {
            model: [false, true]
            Rectangle {
                id: panel
                required property bool modelData
                Layout.fillWidth: true
                implicitHeight: specimens.implicitHeight + 48
                color: modelData ? "#17171C" : "#FFFFFF"
                ColumnLayout {
                    id: specimens
                    x: 24; y: 24
                    spacing: 20
                    Text {
                        text: "Brand · " + (panel.modelData ? "Dark" : "Light") + " · Lite / iOS & Pro"
                        color: panel.modelData ? "#F5F5F7" : "#202024"
                        font.family: FaifoTheme.fontFamily; font.pixelSize: 18
                    }
                    Repeater {
                        model: [17, 32, 64]
                        RowLayout {
                            required property int modelData
                            spacing: 32
                            BrandLockup { size: modelData; dark: panel.modelData; textColor: panel.modelData ? "#F5F5F7" : "#202024" }
                            BrandLockup { edition: "pro"; size: modelData; dark: panel.modelData; textColor: panel.modelData ? "#F5F5F7" : "#202024" }
                        }
                    }
                    RowLayout {
                        spacing: 24
                        Repeater {
                            model: [16, 32, 64, 128]
                            Image {
                                required property int modelData
                                source: "qrc:/qt/qml/FaifoCodeMock/assets/ketplus-mark-v2.png"
                                Layout.preferredWidth: modelData; Layout.preferredHeight: modelData
                                sourceSize: Qt.size(modelData * 2, modelData * 2)
                            }
                        }
                        Repeater {
                            model: ["#FFFFFF", "#17171C"]
                            Item {
                                required property string modelData
                                width: 60; height: 60
                                Shape {
                                    anchors.fill: parent
                                    ShapePath {
                                        fillColor: modelData
                                        strokeColor: panel.modelData ? "#45454D" : "#D9D9E0"
                                        strokeWidth: 0.5
                                        PathSvg { path: "M30 0 C54 0 60 6 60 30 C60 54 54 60 30 60 C6 60 0 54 0 30 C0 6 6 0 30 0 Z" }
                                    }
                                }
                                Image { anchors.fill: parent; anchors.margins: 4; source: "qrc:/qt/qml/FaifoCodeMock/assets/ketplus-mark-v2.png"; sourceSize: Qt.size(1024, 1024) }
                            }
                        }
                        Text { text: "iOS · 60 pt"; color: panel.modelData ? "#F5F5F7" : "#202024"; font.pixelSize: 13 }
                    }
                }
            }
        }
        // The branding data the lockups are drawn from, each value ready to copy.
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: brandData.implicitHeight + 48
            color: FaifoTheme.t.pageBg
            ColumnLayout {
                id: brandData
                x: 24; y: 24
                width: parent.width - 48
                spacing: 12
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        text: "Branding data"
                        color: FaifoTheme.t.textMain
                        font.family: FaifoTheme.fontFamily; font.pixelSize: FaifoTheme.px(18, FaifoTheme.zoom)
                        font.weight: Font.DemiBold
                    }
                    CopyButton { label: "Copy all as JSON"; value: Brand.asJson(); objectName: "brandCopyAll" }
                }
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: "The product is renamed from " + Brand.previousName + " to " + Brand.name
                          + ". The mark is unchanged."
                    color: FaifoTheme.t.textSecondary
                    font.family: FaifoTheme.fontFamily; font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
                }
                Repeater {
                    model: [
                        { label: "Name", value: Brand.name },
                        { label: "Editions", value: Brand.editions.lite + " · " + Brand.editions.pro },
                        { label: "Previous name", value: Brand.previousName },
                        { label: "Wordmark", value: "“" + Brand.wordmark.parts[0] + "” in the text colour, “"
                                                    + Brand.wordmark.parts[1] + "” in the accent" },
                        { label: "Typeface", value: Brand.wordmark.font + ", weight " + Brand.wordmark.weight
                                                    + ", letter spacing " + (Brand.wordmark.letterSpacing * 100).toFixed(1)
                                                    + "% of the size" },
                        { label: "Proportions", value: "mark " + Brand.wordmark.markScale + "× the wordmark size, gap "
                                                       + Brand.wordmark.markGap + "× the mark; "
                                                       + Brand.wordmark.badge.text + " badge text "
                                                       + Brand.wordmark.badge.textScale + "×, border "
                                                       + Brand.wordmark.badge.border + " px, radius "
                                                       + Brand.wordmark.badge.radius * 100 + "% of its height" }
                    ]
                    DataRow { required property var modelData; label: modelData.label; value: modelData.value }
                }
                Repeater {
                    model: Brand.colours
                    DataRow {
                        required property var modelData
                        label: modelData.label
                        value: "Light " + modelData.light + " · Dark " + modelData.dark
                        swatches: [modelData.light, modelData.dark]
                    }
                }
                Repeater {
                    model: Brand.markAssets
                    DataRow {
                        required property var modelData
                        label: "Mark · " + modelData.size
                        value: "mockups/qt/" + modelData.file
                    }
                }
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: Brand.rights
                    color: FaifoTheme.t.textMuted
                    font.family: FaifoTheme.fontFamily; font.pixelSize: FaifoTheme.px(12, FaifoTheme.zoom)
                }
            }
        }
    }

    // Copies `value` and says so for a moment.
    component CopyButton: FaifoButton {
        property string label: "Copy"
        property string value
        text: copied.running ? "Copied" : label
        controlSize: FaifoTheme.ControlSize.Small
        variant: FaifoTheme.ButtonVariant.Secondary
        onClicked: { Mock.copyText(value); copied.restart() }
        Timer { id: copied; interval: 1200 }
    }

    component DataRow: RowLayout {
        property string label
        property string value
        property var swatches: []
        Layout.fillWidth: true
        spacing: 12
        Text {
            Layout.preferredWidth: FaifoTheme.px(180, FaifoTheme.zoom)
            text: parent.label
            color: FaifoTheme.t.textSecondary
            font.family: FaifoTheme.fontFamily; font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
        }
        Repeater {
            model: parent.swatches
            Rectangle {
                required property string modelData
                width: FaifoTheme.px(16, FaifoTheme.zoom); height: width; radius: 4
                color: modelData
                border.color: FaifoTheme.t.panelBorder
            }
        }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: parent.value
            color: FaifoTheme.t.textMain
            font.family: FaifoTheme.fontFamily; font.pixelSize: FaifoTheme.px(13, FaifoTheme.zoom)
        }
        CopyButton { value: parent.value }
    }
}
