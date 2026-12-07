#pragma once

#include "FaifoSegmentedControl.h"

#include <QAction>
#include <QObject>
#include <QTest>

// The main window's ways to its destinations: the sidebar's Agent Workspace | Connections switch,
// and the View menu for files, which left the sidebar.
namespace sidebar_destinations {

inline faifo::SegmentedControl* destinationSwitch(const QObject& root) {
    return root.findChild<faifo::SegmentedControl*>(QStringLiteral("sidebarDestinationSwitch"));
}

// Clicks a segment of the switch: 0 is the Agent Workspace, 1 Connections.
inline bool clickDestination(const QObject& root, const int index) {
    auto* control = destinationSwitch(root);
    if (control == nullptr)
        return false;
    QTest::mouseClick(control, Qt::LeftButton, {}, control->segmentRect(index).center());
    return true;
}

inline bool openAgentWorkspace(const QObject& root) { return clickDestination(root, 0); }
inline bool openConnections(const QObject& root) { return clickDestination(root, 1); }

// View > Focus Explorer shows the files workspace from anywhere.
inline bool openExplorer(const QObject& root) {
    auto* action = root.findChild<QAction*>(QStringLiteral("focusExplorerAction"));
    if (action == nullptr)
        return false;
    action->trigger();
    return true;
}

} // namespace sidebar_destinations
