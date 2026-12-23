import Faifo
import QtQuick
import Faifo as Kit
import QtQuick.Controls.Basic as Basic
import QtQuick.Layouts

ColumnLayout {
    id: navigation
    objectName: "agentProductNavigation"
    required property var workspace
    required property bool compactHeight
    spacing: 0
    implicitHeight: compactHeight ? FaifoTheme.px(259, FaifoTheme.zoom) : FaifoTheme.px(293, FaifoTheme.zoom)
    Layout.minimumHeight: implicitHeight

    Item {
        id: brand
        objectName: "productBrand"
        Layout.fillWidth: true
        Layout.preferredHeight: navigation.compactHeight ? FaifoTheme.px(54, FaifoTheme.zoom) : FaifoTheme.px(67, FaifoTheme.zoom)

        // The FaifoCode lockup, as the mock's sidebar draws it: a 17 px wordmark.
        BrandLockup {
            objectName: "productBrandLockup"
            anchors.left: parent.left
            anchors.leftMargin: FaifoTheme.px(13, FaifoTheme.zoom)
            anchors.verticalCenter: parent.verticalCenter
            size: FaifoTheme.px(17, FaifoTheme.zoom)
        }
    }

    Kit.FaifoNavItem {
        id: quickSearch
        objectName: "productQuickSearch"
        Layout.fillWidth: true
        Layout.leftMargin: FaifoTheme.px(9, FaifoTheme.zoom)
        Layout.rightMargin: FaifoTheme.px(9, FaifoTheme.zoom)
        Layout.bottomMargin: FaifoTheme.px(10, FaifoTheme.zoom)
        text: "Quick search"
        iconName: Kit.FaifoTheme.iconForLucide("search")
        // Elsewhere the hint is Spotlight's binding (MainWindowActions).
        shortcut: Qt.platform.os === "osx" ? "⌘ K" : "Ctrl Shift Space"
        checkable: false
        onClicked: agentHost.requestProductNavigation("search")
    }

    Column {
        id: productNavigation
        objectName: "productNavigation"
        Layout.fillWidth: true
        Layout.leftMargin: FaifoTheme.px(8, FaifoTheme.zoom)
        Layout.rightMargin: FaifoTheme.px(8, FaifoTheme.zoom)
        spacing: FaifoTheme.px(2, FaifoTheme.zoom)

        Repeater {
            objectName: "productNavigationRepeater"
            model: [
                // Symbol names, as in the mock's sidebar.
                { id: "workspace", label: "Agent Workspace", icon: "chats" },
                { id: "explorer", label: "Files & Editor", icon: "folder" },
                { id: "source-control", label: "Source Control", icon: "branch" },
                { id: "connections", label: "Connections", icon: "network" }
            ]
            delegate: Kit.FaifoNavItem {
                required property var modelData
                objectName: "productNavigation_" + modelData.id
                width: parent.width
                text: modelData.label
                iconName: modelData.icon
                checked: modelData.id === "workspace"
                onClicked: agentHost.requestProductNavigation(modelData.id)
            }
        }
    }

    Rectangle {
        id: divider
        Layout.fillWidth: true
        Layout.preferredHeight: 1
        Layout.leftMargin: FaifoTheme.px(11, FaifoTheme.zoom)
        Layout.rightMargin: FaifoTheme.px(11, FaifoTheme.zoom)
        Layout.topMargin: navigation.compactHeight ? FaifoTheme.px(10, FaifoTheme.zoom) : FaifoTheme.px(18, FaifoTheme.zoom)
        Layout.bottomMargin: navigation.compactHeight ? FaifoTheme.px(10, FaifoTheme.zoom) : FaifoTheme.px(14, FaifoTheme.zoom)
        color: FaifoTheme.t.panelBorder
    }
}
