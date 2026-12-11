#pragma once

#include <QDir>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

namespace faifocode::daemon::recorded_read {

inline bool isFileReadTool(const QJsonObject& item) {
    const auto type = item.value("type");
    const auto tool = item.value("tool").toString(item.value("name").toString()).toLower();
    return (type == "dynamicToolCall" || type == "mcpToolCall") &&
           (tool == "read" || tool == "read_file");
}

inline QStringList completedPaths(const QJsonObject& item) {
    if (item.value("status") != "completed")
        return {};
    if (item.value("type") == "commandExecution") {
        const auto actions = item.value("commandActions").toArray();
        if (item.value("exitCode") != 0 || actions.size() != 1)
            return {};
        const auto action = actions.first().toObject();
        const auto path = action.value("path").toString();
        if (action.value("type") != "read" || path.isEmpty())
            return {};
        if (QDir::isAbsolutePath(path))
            return {path};
        const auto cwd = item.value("cwd").toString();
        return QDir::isAbsolutePath(cwd) ? QStringList{QDir(cwd).filePath(path)} : QStringList{};
    }
    if (!isFileReadTool(item))
        return {};
    const auto result = item.value("result").toObject().value("isError");
    if ((item.contains("success") && item.value("success") != true) || result.toBool() ||
        result.toInt() != 0)
        return {};
    const auto arguments = item.value("arguments").toObject();
    return {item.value("path").toString(), arguments.value("path").toString(),
            arguments.value("file_path").toString(), arguments.value("notebook_path").toString()};
}

} // namespace faifocode::daemon::recorded_read
