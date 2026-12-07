import Faifo
import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts
import Faifo as Kit

// The composer's Mode menu, drawn from faifo::menuRecipe and faifo::menuItemRecipe like the
// mock's FaifoMenu. It stays a popup of its own so a full-access row can carry its Enable chip.
Basic.Popup {
    id: permissionMenu
    required property var workspace
    required property var anchorItem
    readonly property var root: workspace
    readonly property var recipe: FaifoTheme.menuRecipe(FaifoTheme.dark, FaifoTheme.zoom)
    // Room above the anchor, measured when the menu opens; taller content scrolls inside it.
    property real space: Number.POSITIVE_INFINITY
    function measureSpace() {
        space = Math.max(FaifoTheme.px(80, FaifoTheme.zoom), anchorItem.mapToItem(root, 0, 0).y - 4 - FaifoTheme.px(8, FaifoTheme.zoom));
    }
    objectName: "permissionMenu"
    focus: true
    onAboutToShow: measureSpace()
    onOpened: permissionItems.forceActiveFocus()
    y: -height - 4
    x: Math.min(0, root.width - anchorItem.mapToItem(root, 0, 0).x - width - 12)
    width: Math.min(FaifoTheme.px(340, FaifoTheme.zoom), root.width - FaifoTheme.px(24, FaifoTheme.zoom))
    height: Math.min(permissionItems.implicitHeight + 2 * padding, space)
    padding: recipe.padding
    Connections {
        target: permissionMenu.root
        enabled: permissionMenu.visible
        function onHeightChanged() { permissionMenu.measureSpace() }
    }
    background: Item {
        FaifoShadow {
            anchors.fill: parent
            radius: permissionMenu.recipe.radius
            shadowX: permissionMenu.recipe.shadowX
            shadowY: permissionMenu.recipe.shadowY
            shadowBlur: permissionMenu.recipe.shadowBlur
            shadowSpread: permissionMenu.recipe.shadowSpread
            shadowColor: permissionMenu.recipe.shadowColor
        }
        Rectangle {
            anchors.fill: parent
            radius: permissionMenu.recipe.radius
            color: permissionMenu.recipe.background
            border.width: 1
            border.color: permissionMenu.recipe.border
        }
    }
    contentItem: Flickable {
        id: permissionScroll
        objectName: "permissionMenuScroll"
        clip: true
        contentWidth: width
        contentHeight: permissionItems.implicitHeight
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds
        Basic.ScrollBar.vertical: Basic.ScrollBar { policy: permissionScroll.interactive ? Basic.ScrollBar.AsNeeded : Basic.ScrollBar.AlwaysOff }
        Column {
            id: permissionItems
            width: permissionScroll.width
            focus: true
            Keys.onPressed: function (event) {
                const choice = event.key - Qt.Key_1;
                if (choice >= 0 && choice < root.permissionProfiles.length) {
                    root.permission = root.permissionProfiles[choice].id;
                    root.publishConversationConfiguration();
                    permissionMenu.close();
                    event.accepted = true;
                }
            }
            Text {
                readonly property var item: FaifoTheme.menuItemRecipe(FaifoTheme.dark, FaifoTheme.zoom, false, true, 0)
                width: parent.width
                height: permissionMenu.recipe.sectionHeight
                leftPadding: item.paddingStart
                rightPadding: item.paddingEnd
                verticalAlignment: Text.AlignVCenter
                text: "Mode"
                color: permissionMenu.recipe.sectionText
                font.family: FaifoTheme.fontFamily
                font.pixelSize: permissionMenu.recipe.sectionPixels
                Accessible.role: Accessible.StaticText
            }
            Repeater {
                model: root.permissionProfiles
                Basic.ItemDelegate {
                    id: permissionOption
                    required property var modelData
                    required property int index
                    readonly property bool chosen: root.permission === modelData.id
                    readonly property bool elevated: modelData.elevated === true
                    readonly property var recipe: FaifoTheme.menuItemRecipe(FaifoTheme.dark, FaifoTheme.zoom, hovered || visualFocus, enabled, elevated ? 2 : 0)
                    objectName: "permissionOption_" + modelData.id
                    width: permissionItems.width
                    implicitHeight: Math.max(recipe.height, optionRow.implicitHeight + 2 * recipe.paddingStart)
                    leftPadding: recipe.paddingStart
                    rightPadding: recipe.paddingEnd
                    topPadding: 0
                    bottomPadding: 0
                    hoverEnabled: true
                    Accessible.role: Accessible.MenuItem
                    Accessible.name: modelData.label
                    Accessible.description: modelData.description || ""
                    Accessible.checkable: true
                    Accessible.checked: chosen
                    contentItem: Item {
                        implicitHeight: optionRow.implicitHeight
                        Row {
                            id: optionRow
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - trailing.width - 4 * spacing
                            spacing: permissionOption.recipe.spacing
                            Item {
                                width: permissionOption.recipe.checkSize
                                height: title.implicitHeight
                                FaifoIcon {
                                    objectName: "permissionCheck"
                                    anchors.centerIn: parent
                                    visible: permissionOption.chosen
                                    name: "check"
                                    box: permissionOption.recipe.iconSize
                                    color: permissionOption.recipe.text
                                }
                            }
                            FaifoIcon {
                                anchors.top: parent.top
                                anchors.topMargin: Math.round((title.implicitHeight - box) / 2)
                                name: FaifoTheme.iconForLucide((root.permissionIconSource(permissionOption.modelData.id)).toString().split("/").pop().replace(/\.svg$/, ""))
                                box: permissionOption.recipe.iconSize
                                color: permissionOption.recipe.text
                            }
                            Column {
                                width: Math.max(0, optionRow.width - 2 * optionRow.spacing - permissionOption.recipe.checkSize - permissionOption.recipe.iconSize)
                                spacing: permissionOption.recipe.descriptionGap
                                Text {
                                    id: title
                                    width: parent.width
                                    text: permissionOption.modelData.label
                                    elide: Text.ElideRight
                                    color: permissionOption.recipe.text
                                    font.family: FaifoTheme.fontFamily
                                    font.pixelSize: permissionOption.recipe.fontPixels
                                }
                                Text {
                                    width: parent.width
                                    visible: text !== ""
                                    text: permissionOption.modelData.description || ""
                                    wrapMode: Text.Wrap
                                    lineHeight: 1.5
                                    color: permissionOption.recipe.description
                                    font.family: FaifoTheme.fontFamily
                                    font.pixelSize: permissionOption.recipe.descriptionPixels
                                }
                            }
                        }
                        // Beside the title line, like a FaifoMenuItem shortcut; Enable marks an elevated mode not in use.
                        Row {
                            id: trailing
                            anchors.right: parent.right
                            anchors.top: optionRow.top
                            height: title.implicitHeight
                            spacing: permissionOption.recipe.spacing
                            Rectangle {
                                visible: permissionOption.elevated && !permissionOption.chosen
                                anchors.verticalCenter: parent.verticalCenter
                                width: enableText.implicitWidth + FaifoTheme.px(12, FaifoTheme.zoom)
                                height: enableText.implicitHeight + FaifoTheme.px(4, FaifoTheme.zoom)
                                radius: FaifoTheme.px(5, FaifoTheme.zoom)
                                color: "transparent"
                                border.width: 1
                                border.color: permissionOption.recipe.text
                                Text {
                                    id: enableText
                                    anchors.centerIn: parent
                                    text: "Enable"
                                    color: permissionOption.recipe.text
                                    font.family: FaifoTheme.fontFamily
                                    font.pixelSize: permissionOption.recipe.descriptionPixels
                                }
                            }
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: String(permissionOption.index + 1)
                                color: FaifoTheme.menuItemRecipe(FaifoTheme.dark, FaifoTheme.zoom, permissionOption.hovered || permissionOption.visualFocus, permissionOption.enabled, 0).description
                                font.family: FaifoTheme.fontFamily
                                font.pixelSize: permissionOption.recipe.fontPixels
                            }
                        }
                    }
                    background: Rectangle {
                        radius: permissionOption.recipe.radius
                        color: permissionOption.recipe.background
                    }
                    onClicked: {
                        root.permission = modelData.id;
                        root.publishConversationConfiguration();
                        permissionMenu.close();
                    }
                }
            }
        }
    }
}
