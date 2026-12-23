// SPDX-License-Identifier: MPL-2.0
import QtQuick
import Faifo

// A choice of two or three short words in one control. `chosen` is the owner's value: the kit's
// control writes its own currentIndex, which would end a binding to it.
FaifoSegmentedControl {
    property int chosen: 0
    anchors.verticalCenter: parent ? parent.verticalCenter : undefined
    onChosenChanged: currentIndex = chosen
    Component.onCompleted: currentIndex = chosen
}
