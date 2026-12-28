#pragma once

#include <QAbstractButton>
#include <QAction>
#include <QObject>
#include <QTest>
#include <QWidget>

// The main window's ways to its destinations: the sidebar's Connections button beside the
// account, and the View menu for the Agent Workspace and files.
namespace sidebar_destinations {

inline QAbstractButton* connectionsButton(const QObject& root) {
    return root.findChild<QAbstractButton*>(QStringLiteral("sidebarConnections"));
}

// Clicks the button unless Connections is already open: a lit one closes it.
inline bool openConnections(const QObject& root) {
    auto* button = connectionsButton(root);
    if (button == nullptr)
        return false;
    if (!button->isChecked())
        QTest::mouseClick(button, Qt::LeftButton);
    return true;
}

// View > Agent Workspace, from `root`'s window.
inline bool openAgentWorkspace(const QObject& root) {
    const auto* widget = qobject_cast<const QWidget*>(&root);
    if (widget == nullptr)
        return false;
    auto* action = widget->window()->findChild<QAction*>(QStringLiteral("agentWorkspaceAction"));
    if (action == nullptr)
        return false;
    if (!action->isChecked())
        action->trigger();
    return true;
}

// View > Focus Explorer shows the files workspace from anywhere.
inline bool openExplorer(const QObject& root) {
    auto* action = root.findChild<QAction*>(QStringLiteral("focusExplorerAction"));
    if (action == nullptr)
        return false;
    action->trigger();
    return true;
}

} // namespace sidebar_destinations
