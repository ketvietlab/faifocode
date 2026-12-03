#include "SidebarRepository.h"
#include "runtime/SessionHost.h"
#include "runtime/TeamWorktreeRemoval.h"
#include "storage/LocalJournal.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
namespace ketplus::daemon {
QJsonObject SessionHost::workspaceCatalog(const QString& type, const QJsonObject& payload) {
    const auto fail = [](const char* code, const char* message) {
        return QJsonObject{{"ok", false}, {"error_code", code}, {"error_message", message}};
    };
    if (type == "workspace.list") {
        const auto removed = journal_->removedWorkspaceRepositories();
        if (!removed)
            return fail("storage_error", "Removed repositories could not be read.");
        const auto catalog = journal_->worktreeRepositories();
        QJsonArray entries;
        for (const auto& path : journal_->worktreePaths()) {
            const auto placement = discoverSidebarRepository(path);
            const QFileInfo file(path);
            QString repository = placement.value_or(QString{});
            if (repository.isEmpty()) {
                repository = catalog.value(path);
                if (repository.isEmpty())
                    repository = file.canonicalFilePath();
                if (repository.isEmpty())
                    repository = path;
            }
            if (removed->contains(repository))
                continue;
            QJsonObject entry{
                {"path", path}, {"available", file.isDir()}, {"repository_path", repository}};
            if (placement)
                entry.insert("sidebar_repository_visible", !placement->isEmpty());
            entries.append(entry);
        }
        return {{"ok", true},
                {"workspaces", entries},
                {"removed_repositories", QJsonArray::fromStringList(*removed)}};
    }
    if (type == "workspace.repository.preview" || type == "workspace.repository.remove")
        return removeWorkspaceRepository(type, payload);
    if (type == "workspace.repository.restore") {
        const auto path = QFileInfo(payload.value("path").toString()).canonicalFilePath();
        const auto removed = journal_->removedWorkspaceRepositories();
        if (!removed)
            return fail("storage_error", "Removed repositories could not be read.");
        if (!removed->contains(path))
            return {{"ok", true}, {"path", path}};
        QString error;
        if (team_git::repositoryCheckouts(path, &error).isEmpty())
            return {{"ok", false}, {"error_code", "invalid_repository"}, {"error_message", error}};
        if (!journal_->rememberWorktree(path) || !journal_->restoreWorkspaceRepository(path))
            return fail("storage_error", "Unable to restore the repository to the workspace.");
        emit noticeReady("workspace.repository.changed", {{"path", path}, {"removed", false}});
        return {{"ok", true}, {"path", path}};
    }
    if (type != "workspace.register" && type != "workspace.unregister")
        return fail("unknown_operation", "Unknown workspace operation.");
    const auto supplied = payload.value("path").toString();
    if (!QDir::isAbsolutePath(supplied))
        return fail("invalid_workspace", "Use an absolute workspace path.");
    auto path = QFileInfo(supplied).canonicalFilePath();
    if (type == "workspace.unregister") {
        // A deleted checkout can still be retired by its exact registered path.
        if (path.isEmpty())
            path = QDir::cleanPath(supplied);
        for (const auto& session : journal_->sessions())
            if (session.worktreePath == path)
                return fail("workspace_in_use",
                            "Delete this workspace's conversations before unregistering it.");
        if (!journal_->forgetWorktree(path))
            return fail("storage_error", "Unable to unregister the workspace.");
    } else {
        if (path.isEmpty() || !QFileInfo(path).isDir() ||
            !QFileInfo::exists(QDir(path).filePath(".git")))
            return fail("invalid_workspace", "Register the root of an existing Git checkout.");
        QProcess git;
        git.start(QStringLiteral("git"), {QStringLiteral("-C"), path, QStringLiteral("rev-parse"),
                                          QStringLiteral("--show-toplevel")});
        const bool checkout = git.waitForFinished(3000) &&
                              git.exitStatus() == QProcess::NormalExit && git.exitCode() == 0 &&
                              QFileInfo(QString::fromUtf8(git.readAllStandardOutput()).trimmed())
                                      .canonicalFilePath() == path;
        if (!checkout) {
            if (git.state() != QProcess::NotRunning) {
                git.kill();
                git.waitForFinished(1000);
            }
            return fail("invalid_workspace", "Register the root of an existing Git checkout.");
        }
        if (!journal_->rememberWorktree(path))
            return fail("storage_error", "Unable to register the workspace.");
        if (const auto repository = discoverSidebarRepository(path);
            repository && !repository->isEmpty()) {
            const auto removed = journal_->removedWorkspaceRepositories();
            if (!removed)
                return fail("storage_error", "Removed repositories could not be read.");
            if (removed->contains(*repository)) {
                if (!journal_->restoreWorkspaceRepository(*repository))
                    return fail("storage_error",
                                "Unable to restore the repository to the workspace.");
                emit noticeReady("workspace.repository.changed",
                                 {{"path", *repository}, {"removed", false}});
            }
        }
    }
    return {{"ok", true}, {"path", path}};
}
} // namespace ketplus::daemon
