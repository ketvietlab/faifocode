#pragma once
#include <QJsonObject>
#include <QStringList>
#include <QWidget>
#include <functional>

namespace faifocode {
using ExecutionWorktreeRequest = std::function<void(
    const QString&, const QJsonObject&, std::function<void(const QJsonObject&, const QString&)>)>;
void showExecutionWorktreeDialog(QWidget* parent, ExecutionWorktreeRequest request,
                                 std::function<void(const QString&)> selected,
                                 const QString& fileContextPath = {},
                                 const QStringList& repositories = {},
                                 const QString& currentRepository = {},
                                 // Create worktree… for this conversation: the repository the
                                 // picker lists and the context revision it last read.
                                 std::function<void(const QString&, qint64)> createWorktree = {},
                                 // In a machine window, the repository of a worktree there, or
                                 // empty. Without it paths are looked up on this computer.
                                 std::function<QString(const QString&)> machineRepositoryOf = {},
                                 // Set up or test… the conversation's current worktree.
                                 std::function<void()> setUpWorktree = {});
} // namespace faifocode
