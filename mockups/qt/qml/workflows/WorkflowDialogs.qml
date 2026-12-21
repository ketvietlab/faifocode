// SPDX-License-Identifier: MPL-2.0
import QtQuick

// The dialogs of the flows that open from more than one place.
Item {
    id: dialogs
    required property var window
    property alias createWorktree: createWorktree
    property alias build: build
    property alias prTarget: prTarget
    function closeAll() { createWorktree.close(); build.close(); prTarget.close() }

    CreateWorktreeDialog { id: createWorktree; window: dialogs.window }
    BuildDialog { id: build; window: dialogs.window }
    PrTargetDialog { id: prTarget; window: dialogs.window }
}
