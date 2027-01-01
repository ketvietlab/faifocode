#include "SidebarRepository.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
namespace faifocode::daemon {

bool SessionHost::restoreRemovedWorkspace(const QString& repository, const QString& worktree) {
    const auto removed = journal_->removedWorkspaceRepositories();
    if (!removed)
        return false;
    // Entries stored under a junction name the same repository.
    const auto wanted = followJunctions(repository);
    QStringList entries = *removed;
    entries.removeIf([&](const QString& entry) { return followJunctions(entry) != wanted; });
    if (entries.isEmpty())
        return true;
    if (!journal_->rememberWorktree(worktree))
        return false;
    for (const auto& entry : std::as_const(entries))
        if (!journal_->restoreWorkspaceRepository(entry))
            return false;
    emit noticeReady("workspace.repository.changed", {{"path", wanted}, {"removed", false}});
    return true;
}

void SessionHost::restoreWorkspaceForConversation(const StoredSession& session) {
    if (session.sidebarRepository && !session.sidebarRepository->isEmpty() &&
        !restoreRemovedWorkspace(*session.sidebarRepository, session.worktreePath))
        qWarning("Unable to restore workspace repository for new conversation: %s",
                 qUtf8Printable(journal_->errorString()));
}

std::optional<std::pair<QString, qint64>>
SessionHost::localRepositorySession(const QString& sessionId) const {
    const auto session = sessions_.constFind(sessionId);
    if (session == sessions_.cend() || !session->stored.archivedAt.isEmpty())
        return {};
    const QString directory = executionDirectory(*session);
    if (directory.isEmpty() || directory != session->stored.worktreePath ||
        !journal_->worktreePaths().contains(directory))
        return {};
    return std::pair{directory, session->stored.contextRevision};
}

QStringList SessionHost::ownerWorkspaceRoots() const { return journal_->worktreePaths(); }

QJsonObject SessionHost::workspaceCatalog(const QString& type, const QJsonObject& payload) {
    const auto fail = [](const char* code, const char* message) {
        return QJsonObject{{"ok", false}, {"error_code", code}, {"error_message", message}};
    };
    if (type == "workspace.list") {
        const auto removed = journal_->removedWorkspaceRepositories();
        if (!removed)
            return fail("storage_error", "Removed repositories could not be read.");
        const auto catalog = journal_->worktreeRepositories();
        const auto removedIdentities = followJunctions(*removed);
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
                repository = followJunctions(repository);
            }
            if (removedIdentities.contains(repository))
                continue;
            QJsonObject entry{
                {"path", path}, {"available", file.isDir()}, {"repository_path", repository}};
            if (placement)
                entry.insert("sidebar_repository_visible", !placement->isEmpty());
            entries.append(entry);
        }
        return {{"ok", true},
                {"workspaces", entries},
                {"removed_repositories", QJsonArray::fromStringList(removedIdentities)}};
    }
    if (type == "workspace.repository.preview" || type == "workspace.repository.remove")
        return fail("async_required", "Repository removal needs deferred dispatch.");
    if (type == "workspace.repository.restore") {
        const auto path =
            followJunctions(QFileInfo(payload.value("path").toString()).canonicalFilePath());
        const auto removed = journal_->removedWorkspaceRepositories();
        if (!removed)
            return fail("storage_error", "Removed repositories could not be read.");
        if (!followJunctions(*removed).contains(path))
            return {{"ok", true}, {"path", path}};
        if (discoverSidebarRepository(path) != path)
            return fail("invalid_repository", "Select the repository's main checkout.");
        if (!restoreRemovedWorkspace(path, path))
            return fail("storage_error", "Unable to restore the repository to the workspace.");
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
        if (workspaceWorktreeRemovalPending(path))
            return fail("repository_busy",
                        "This worktree is being removed. Choose another worktree.");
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
            repository && !repository->isEmpty() && !restoreRemovedWorkspace(*repository, path))
            return fail("storage_error", "Unable to restore the repository to the workspace.");
    }
    return {{"ok", true}, {"path", path}};
}
} // namespace faifocode::daemon
