#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/FileReveal.h"
#include "app/MainWindow.h"
#include "app/TranscriptFileType.h"
#include "editor/EditorWidget.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QPointer>
#include <QRegularExpression>
#include <QStatusBar>
#include <QUrl>

namespace faifocode {
namespace {

QString normalizedPath(const QString& path) {
    if (path.isEmpty()) {
        return {};
    }
    const QFileInfo file(path);
    const QString canonical = file.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? file.absoluteFilePath() : canonical);
}

bool transcriptPathInWorktree(const QString& path, const QString& worktree) {
    const QString root = normalizedPath(worktree);
    return !root.isEmpty() && (path == root || path.startsWith(root + QLatin1Char('/')));
}

struct TranscriptFileLocation {
    QString path;
    int line = 0;
};

// "/C:/…", the path of a file URL, names drive C on Windows, not a folder of the current drive.
QString fromRootedDrive(QString path) {
#ifdef Q_OS_WIN
    if (path.size() > 3 && path.at(0) == u'/' && path.at(1).isLetter() && path.at(2) == u':' &&
        path.at(3) == u'/')
        path.remove(0, 1);
#endif
    return path;
}

TranscriptFileLocation transcriptFileLocation(const QString& link) {
    static const QRegularExpression position(QStringLiteral(R"(^(.+?):(\d+)(?::\d+)?$)"));
    const auto match = position.match(link);
    const auto decode = [](const QString& value) {
        const QUrl url(value);
        if (url.isLocalFile())
            return url.toLocalFile();
        // A drive path, a letter, ':' and a separator but not "://", is not a URL with a scheme.
        // Only Windows finds it absolute.
        static const QRegularExpression drivePath(QStringLiteral(R"(\A[A-Za-z]:(?!//)[\\/])"));
        if (drivePath.match(value).hasMatch() && QDir::isAbsolutePath(value))
            return QUrl::fromPercentEncoding(value.toUtf8());
        return url.scheme().isEmpty() ? url.path(QUrl::FullyDecoded) : QString{};
    };
    if (match.hasMatch()) {
        const auto path = fromRootedDrive(decode(match.captured(1)));
        if (!path.isEmpty())
            return {path, match.captured(2).toInt()};
    }
    return {fromRootedDrive(decode(link)), 0};
}

} // namespace

// Links in transcripts come from model output, so where they lead is decided here and not by
// the platform: text opens in the editor, viewer types open after a check, everything else is
// revealed, and URLs other than web and mail ask first.
void MainWindow::openTranscriptLink(const QString& link, bool diff) {
    // ADR 0144: a path in a machine's transcript names the machine's file, not This Mac's.
    if (refuseOnMachine(tr("Opening files")))
        return;
    if (isRemoteFileLink(link)) {
        statusBar()->showMessage(
            QStringLiteral("Refused a link to a network location: %1").arg(link), 5000);
        return;
    }
    // The checkout the agent actually ran in can differ from the conversation's path.
    const QString executionRoot =
        agentWorkspace_->activePath().isEmpty() ? workspaceRoot_ : agentWorkspace_->executionPath();
    const auto location = transcriptFileLocation(link);
    if (location.path.isEmpty()) {
        if (!diff)
            openTranscriptUrl(link);
        return;
    }
    QString path = location.path;
    if (path.startsWith(QStringLiteral("~/")))
        path = QDir::home().filePath(path.mid(2));
    else if (!QDir::isAbsolutePath(path))
        path = QDir(executionRoot).filePath(path);
    if (isRemoteFileLink(path)) {
        statusBar()->showMessage(
            QStringLiteral("Refused a link to a network location: %1").arg(path), 5000);
        return;
    }
    const QString canonical = normalizedPath(path);
    if (!transcriptPathInWorktree(canonical, executionRoot)) {
        // A file outside the worktree opens as any other file the user can read; it has no
        // diff in this checkout.
        openResolvedTranscriptFile(canonical, location.line, false);
        return;
    }
    path = canonical;
    if (diff) {
        if (QFileInfo(path).isFile())
            openTranscriptFile(path, true);
        else
            statusBar()->showMessage(QStringLiteral("File not found: %1").arg(link), 3000);
        return;
    }
    openResolvedTranscriptFile(path, location.line, true);
}

void MainWindow::openRecordedTranscriptLink(const QString& link, qint64 cursor) {
    if (refuseOnMachine(tr("Opening files")))
        return;
    const auto location = transcriptFileLocation(link);
    if (isRemoteFileLink(link) || isRemoteFileLink(location.path)) {
        statusBar()->showMessage(tr("Refused a link to a network location: %1").arg(link), 5000);
        return;
    }
    if (location.path.isEmpty()) {
        openTranscriptUrl(link);
        return;
    }
    // An absolute path names its file wherever it is. Only a relative path needs the checkout
    // the event ran in, which can differ from the conversation's current one.
    if (QDir::isAbsolutePath(location.path) || location.path.startsWith(QStringLiteral("~/"))) {
        openTranscriptLink(link, false);
        return;
    }
    const auto activePath = agentWorkspace_->activePath();
    const auto conversation = agentManager_->activeConversationId(activePath);
    if (conversation.isEmpty()) {
        statusBar()->showMessage(tr("This conversation has no verified access to the file."), 5000);
        return;
    }
    const auto path = QDir::cleanPath(location.path);
    auto self = QPointer<MainWindow>(this);
    agentManager_->executionWorktreeCommand(
        activePath, QStringLiteral("session.resource.resolve"),
        {{"event_cursor", cursor}, {"path", path}},
        [self, activePath, conversation, cursor, line = location.line](const QJsonObject& reply,
                                                                       const QString& error) {
            if (!self || self->agentWorkspace_->activePath() != activePath ||
                self->agentManager_->activeConversationId(activePath) != conversation)
                return;
            if (!error.isEmpty() || !reply.value("ok").toBool() ||
                reply.value("event_cursor").toInteger() != cursor) {
                const auto note = reply.value("error_message").toString();
                self->statusBar()->showMessage(
                    note.isEmpty() ? self->tr("The file has no verified source.") : note, 5000);
                return;
            }
            const auto outside = reply.value("external_file").toString();
            if (!outside.isEmpty()) {
                self->openResolvedTranscriptFile(outside, line, false);
                return;
            }
            const auto root = reply.value("worktree_path").toString();
            const auto relative = reply.value("path").toString();
            const auto target = QFileInfo(QDir(root).filePath(relative)).canonicalFilePath();
            if (!QDir::isAbsolutePath(root) || relative.isEmpty() ||
                QDir::isAbsolutePath(relative) || target.isEmpty() ||
                !transcriptPathInWorktree(target, root) ||
                QDir(root).relativeFilePath(target).split('/').contains(".git",
                                                                        Qt::CaseInsensitive)) {
                self->statusBar()->showMessage(
                    self->tr("The recorded file is missing or outside the source worktree."), 5000);
                return;
            }
            self->openResolvedTranscriptFile(target, line, false);
        });
}

void MainWindow::openResolvedTranscriptFile(const QString& path, int line, bool followFileContext) {
    const TranscriptFileAction action = transcriptFileAction(path);
    if (action == TranscriptFileAction::Reveal) {
        // Folders, apps and executables are shown, never launched from a link.
        file_reveal::reveal(path);
        statusBar()->showMessage(QStringLiteral("Revealed instead of opening: %1").arg(path), 4000);
    } else if (action == TranscriptFileAction::View) {
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
            statusBar()->showMessage(QStringLiteral("Could not open: %1").arg(path), 3000);
    } else if (action == TranscriptFileAction::Edit) {
        if (followFileContext)
            openTranscriptFile(path, false);
        else
            openFile(path);
        if (auto* editor = currentEditor();
            line > 0 && editor && normalizedPath(editor->document().filePath()) == path)
            editor->goToLine(line);
    } else {
        statusBar()->showMessage(QStringLiteral("File not found: %1").arg(path), 3000);
    }
}

void MainWindow::openTranscriptUrl(const QUrl& url) {
    switch (transcriptUrlAction(url)) {
    case TranscriptUrlAction::Open:
        QDesktopServices::openUrl(url);
        return;
    case TranscriptUrlAction::Confirm:
        if (QMessageBox::question(this, QStringLiteral("Open link?"),
                                  QStringLiteral("An agent link opens another app:\n\n%1\n\n"
                                                 "Only continue if you expected this link.")
                                      .arg(url.toDisplayString()),
                                  QMessageBox::Open | QMessageBox::Cancel,
                                  QMessageBox::Cancel) == QMessageBox::Open)
            QDesktopServices::openUrl(url);
        return;
    case TranscriptUrlAction::Refuse:
        statusBar()->showMessage(
            QStringLiteral("Refused a link to a network location: %1").arg(url.toDisplayString()),
            5000);
        return;
    }
}

} // namespace faifocode
