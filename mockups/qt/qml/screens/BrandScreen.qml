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
                        text: "Brand · " + (panel.modelData ? "Dark" : "Light") + " · desktop and iOS"
                        color: panel.modelData ? "#F5F5F7" : "#202024"
                        font.family: FaifoTheme.fontFamily; font.pixelSize: 18
                    }
                    Repeater {
                        model: [17, 32, 64]
                        BrandLockup {
                            required property int modelData
                            size: modelData
                            dark: panel.modelData
                        }
                    }
                    RowLayout {
                        spacing: 24
                        Repeater {
                            model: [16, 32, 64, 128]
                            Image {
                                required property int modelData
                                source: "qrc:/qt/qml/FaifoCodeMock/assets/faifocode-app-icon.png"
                                Layout.preferredWidth: modelData; Layout.preferredHeight: modelData
                                sourceSize: Qt.size(modelData * 2, modelData * 2)
                            }
                        }
                        Repeater {
                            model: ["", "-dark"]
                            Item {
                                id: iosTile
                                required property string modelData
                                width: 60; height: 60
                                Image {
                                    anchors.fill: parent
                                    source: "qrc:/qt/qml/FaifoCodeMock/assets/faifocode-icon" + iosTile.modelData + ".svg"
                                    sourceSize: Qt.size(240, 240)
                                }
                                // The panel's colour over the corners iOS cuts off.
                                Shape {
                                    anchors.fill: parent
                                    ShapePath {
                                        fillColor: panel.color
                                        fillRule: ShapePath.OddEvenFill
                                        strokeColor: "transparent"
                                        PathSvg { path: "M-1 -1 H61 V61 H-1 Z M30 0 C54 0 60 6 60 30 C60 54 54 60 30 60 C6 60 0 54 0 30 C0 6 6 0 30 0 Z" }
                                    }
                                }
                            }
                        }
                        Text { text: "iOS · 60 pt"; color: panel.modelData ? "#F5F5F7" : "#202024"; font.pixelSize: 13 }
                    }
                }
            }
        }
        // The branding data the logo is drawn from, each value ready to copy.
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
                Repeater {
                    model: [
                        { label: "Name", value: Brand.name },
                        { label: "Editions", value: Brand.editions.lite + " · " + Brand.editions.pro },
                        { label: "Proportions", value: "Drawing " + Brand.logo.width + " × " + Brand.logo.height
                                                       + ", " + Brand.logo.boxScale
                                                       + "× as high as the size of the type beside it" }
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
                    model: Brand.logoAssets
                    DataRow {
                        required property var modelData
                        label: "Logo · " + modelData.ground
                        value: modelData.file
                    }
                }
                Repeater {
                    model: Brand.iconAssets
                    DataRow {
                        required property var modelData
                        label: "Icon · " + modelData.use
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
