import Faifo
import QtQuick
import Faifo as Kit

Kit.FaifoActivityRow {
    id: activityHeader
    required property var activity

    objectName: "transcriptActivityHeader"
    width: parent.width
    height: Math.max(recipe.height, activityTitle.implicitHeight)
    contentItem: Item {}
    activeFocusOnTab: false
    readonly property real titleDecorationsWidth: activityTitle.x
        + FaifoTheme.px(8, FaifoTheme.zoom) + browserOpen.width + browserOpen.anchors.rightMargin
        + detailChevron.width
    Accessible.name: activity.displayTitle
    Accessible.description: activity.hasDetails ? (activity.expanded ? "Collapse details" : "Expand details") : ""
    // Height of one title line; the icon and chevron centre on the first line.
    FontMetrics {
        id: titleMetrics
        font: activityTitle.font
    }
    readonly property real titleTop: Math.max(0, (height - activityTitle.implicitHeight) / 2)
    readonly property real firstLineCenter: titleTop + titleMetrics.height / 2
    Rectangle {
        anchors.fill: parent
        color: "transparent"
        border.color: activity.activeFocus ? FaifoTheme.t.colorFocus : "transparent"
        radius: activityHeader.recipe.radius
    }

    FaifoIcon {
        id: activityIcon
        objectName: "transcriptActivityIcon"
        width: activityHeader.recipe.iconSize
        height: activityHeader.recipe.iconSize
        anchors.left: parent.left
        anchors.leftMargin: activityHeader.recipe.paddingInline
        y: Math.round(activityHeader.firstLineCenter - height / 2)
        name: activity.status === "failed" ? FaifoTheme.iconForLucide("circle-x") : activity.iconName()
        color: activity.running ? FaifoTheme.t.accentText : activityHeader.recipe.text
        box: activityHeader.recipe.iconSize
    }

    Text {
        id: activityTitle
        objectName: "transcriptActivityTitle"
        anchors.left: activityIcon.right
        anchors.leftMargin: activityHeader.recipe.spacing
        y: activityHeader.titleTop
        width: Math.min(implicitWidth, browserOpen.x - x - FaifoTheme.px(8, FaifoTheme.zoom))
        // One line, as the mock's step: the title, then what it acted on beside it.
        text: activity.headline
        textFormat: Text.PlainText
        color: titleHover.hovered && activity.opensFile ? FaifoTheme.t.accentText : activityHeader.recipe.text
        font.underline: titleHover.hovered && activity.opensFile
        font.family: FaifoTheme.fontFamily
        font.pixelSize: activityHeader.recipe.fontPixels
        font.weight: Font.Normal
        elide: Text.ElideRight
        maximumLineCount: 1
        HoverHandler {
            id: titleHover
            cursorShape: activity.opensFile ? Qt.PointingHandCursor : Qt.ArrowCursor
        }
    }

    Text {
        id: activityDetail
        objectName: "transcriptActivityDetail"
        anchors.left: activityTitle.right
        anchors.leftMargin: visible ? activityHeader.recipe.spacing : 0
        anchors.right: browserOpen.left
        anchors.rightMargin: FaifoTheme.px(8, FaifoTheme.zoom)
        anchors.baseline: activityTitle.baseline
        visible: text.length > 0
        // A command or a path is never markup; the middle keeps both of its ends.
        text: activity.headDetail
        textFormat: Text.PlainText
        color: activityHeader.recipe.detail
        font.family: FaifoTheme.fontFamily
        font.pixelSize: activityHeader.recipe.detailPixels
        elide: Text.ElideMiddle
        maximumLineCount: 1
    }

    Kit.FaifoIcon {
        id: detailChevron
        objectName: "transcriptActivityChevron"
        anchors.right: parent.right
        anchors.rightMargin: activity.trailingInset
        y: Math.round(activityHeader.firstLineCenter - height / 2)
        width: activity.hasDetails ? FaifoTheme.px(18, FaifoTheme.zoom) : 0
        visible: activity.hasDetails
        name: activity.expanded ? "chevron-up" : "chevron-down"
        box: activityHeader.recipe.chevronSize
        color: activityHeader.recipe.text
    }

    Kit.FaifoButton {
        id: browserOpen
        objectName: "transcriptBrowserOpen"
        visible: activity.browserOpenAction
        anchors.right: detailChevron.left
        anchors.rightMargin: visible ? FaifoTheme.px(8, FaifoTheme.zoom) : 0
        y: Math.round(activityHeader.firstLineCenter - height / 2)
        width: visible ? FaifoTheme.px(46, FaifoTheme.zoom) : 0
        height: FaifoTheme.px(26, FaifoTheme.zoom)
        text: "Open"
        variant: Kit.FaifoTheme.ButtonVariant.Ghost
        controlSize: Kit.FaifoTheme.ControlSize.Small
        background: Item {}
        contentItem: Text {
            text: browserOpen.text
            color: FaifoTheme.t.accentText
            font.family: FaifoTheme.fontFamily
            font.pixelSize: FaifoTheme.assistantMessageRecipe(FaifoTheme.dark, FaifoTheme.zoom).timePixels
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        Accessible.name: "Open " + activity.target
        onClicked: activity.host.openRelativeFile(activity.target)
        HoverHandler {
            cursorShape: Qt.PointingHandCursor
        }
    }

    Rectangle {
        id: runningShine
        objectName: "toolActivityShine"
        visible: activity.running
        anchors.verticalCenter: activityIcon.verticalCenter
        width: FaifoTheme.px(4, FaifoTheme.zoom)
        height: FaifoTheme.px(4, FaifoTheme.zoom)
        radius: FaifoTheme.px(2, FaifoTheme.zoom)
        color: FaifoTheme.t.accent
    }

    TapHandler {
        enabled: activity.visible && activity.enabled && (activity.hasDetails || activity.opensFile)
        // Clicking toggles without taking focus, so no focus outline appears;
        // keyboard focus still shows it. A read row's title opens its file
        // instead, and the chevron still toggles.
        onTapped: function (point) {
            if (activity.browserOpenAction && point.position.x >= browserOpen.x)
                return;
            if (activity.opensFile && (!activity.hasDetails || point.position.x < detailChevron.x - FaifoTheme.px(4, FaifoTheme.zoom)))
                activity.openFile();
            else
                activity.toggleDetails();
        }
    }
    HoverHandler {
        cursorShape: activity.hasDetails ? Qt.PointingHandCursor : Qt.ArrowCursor
    }
}
