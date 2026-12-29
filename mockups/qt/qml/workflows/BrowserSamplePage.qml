// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// The website in the browser tab's sample pictures: the Cinder Trail app under test, drawn at
// 1280 × 800. It stands in for a page's own picture, so it keeps its own colours in both themes.
Rectangle {
    id: page
    property string sample: "trails"
    property bool filtered: false
    property bool opened: false
    readonly property color ink: "#1f2a24"
    readonly property color quiet: "#5d6b63"
    readonly property color line: "#d9e0da"
    readonly property color green: "#2f6b4a"
    readonly property var trails: [
        { name: "Ridge Loop", detail: "8.4 km · 320 m climb · Moderate" },
        { name: "Harbour Path", detail: "5.1 km · 40 m climb · Easy" },
        { name: "Ridge to Falls", detail: "12.7 km · 610 m climb · Hard" },
        { name: "Old Mill Circuit", detail: "6.9 km · 150 m climb · Easy" }
    ]
    readonly property var rows: filtered ? trails.filter(t => t.name.toLowerCase().includes("ridge")) : trails

    component Words: Text {
        color: page.ink
        font.family: FaifoTheme.fontFamily
        font.pixelSize: 18
    }

    width: 1280
    height: 800
    color: "#f6f8f5"

    Rectangle {
        width: parent.width
        height: 72
        color: "#ffffff"
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: page.line }
        Row {
            x: 80
            anchors.verticalCenter: parent.verticalCenter
            spacing: 48
            Words { text: "Cinder Trail"; font.pixelSize: 22; font.weight: Font.Bold; color: page.green }
            Row {
                anchors.verticalCenter: parent.verticalCenter
                spacing: 32
                Words { text: "Trails"; font.weight: Font.DemiBold }
                Words { text: "Map"; color: page.quiet }
                Words { text: "Journal"; color: page.quiet }
            }
        }
    }

    // The list with its filter.
    Column {
        visible: page.sample === "trails"
        x: 80
        y: 112
        width: 1120
        spacing: 24
        Words { text: "Choose a trail"; font.pixelSize: 34; font.weight: Font.Bold }
        Rectangle {
            width: 780
            height: 56
            radius: 8
            color: "#ffffff"
            border.width: page.filtered ? 2 : 1
            border.color: page.filtered ? page.green : page.line
            Words {
                x: 18
                anchors.verticalCenter: parent.verticalCenter
                text: page.filtered ? "ridge" : "Filter trails"
                color: page.filtered ? page.ink : page.quiet
            }
        }
        Words { text: page.rows.length + " trails"; color: page.quiet }
        Column {
            width: 780
            spacing: 14
            Repeater {
                model: page.rows
                Rectangle {
                    id: row
                    required property var modelData
                    required property int index
                    readonly property bool chosen: page.opened && index === 0
                    width: 780
                    height: 92
                    radius: 10
                    color: chosen ? "#e8f1eb" : "#ffffff"
                    border.width: chosen ? 2 : 1
                    border.color: chosen ? page.green : page.line
                    Column {
                        x: 20
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 6
                        Words { text: row.modelData.name; font.pixelSize: 20; font.weight: Font.DemiBold }
                        Words { text: row.modelData.detail; color: page.quiet }
                    }
                }
            }
        }
    }

    // One trail.
    Column {
        visible: page.sample === "ridge"
        x: 80
        y: 112
        width: 1120
        spacing: 20
        Words { text: "Trails  /  Ridge Loop"; color: page.quiet }
        Words { text: "Ridge Loop"; font.pixelSize: 40; font.weight: Font.Bold }
        Words { text: "8.4 km · 320 m climb · Moderate"; color: page.quiet }
        Rectangle {
            width: 1120
            height: 300
            radius: 12
            color: "#dfeadf"
            // The climb, as bars.
            Row {
                anchors.bottom: parent.bottom
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 10
                Repeater {
                    model: [60, 84, 120, 150, 176, 214, 240, 226, 250, 232, 196, 170, 158, 128, 96, 72]
                    Rectangle {
                        required property int modelData
                        anchors.bottom: parent.bottom
                        width: 54
                        height: modelData
                        color: page.green
                        opacity: 0.75
                    }
                }
            }
        }
        Rectangle {
            width: 190
            height: 56
            radius: 8
            color: page.green
            Words { anchors.centerIn: parent; text: "Start this trail"; color: "#ffffff"; font.weight: Font.DemiBold }
        }
    }
}
