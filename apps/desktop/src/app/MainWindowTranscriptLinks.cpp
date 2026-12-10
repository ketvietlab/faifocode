#include "agent/AgentSessionManager.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/FileReveal.h"
#include "app/MainWindow.h"
#include "app/TranscriptFileType.h"
#include "editor/EditorWidget.h"

#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "FaifoTextArea.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTextBlock>
#include <QTextEdit>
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

TranscriptFileLocation transcriptFileLocation(const QString& link) {
    static const QRegularExpression position(QStringLiteral(R"(^(.+?):(\d+)(?::\d+)?$)"));
    const auto match = position.match(link);
    const auto decode = [](const QString& value) {
        const QUrl url(value);
        if (url.isLocalFile())
            return url.toLocalFile();
        if (QDir::isAbsolutePath(value) && !url.scheme().isEmpty())
            return QUrl::fromPercentEncoding(value.toUtf8()); // A drive letter is not a scheme.
        return url.scheme().isEmpty() ? url.path(QUrl::FullyDecoded) : QString{};
    };
    if (match.hasMatch()) {
        const auto path = decode(match.captured(1));
        if (!path.isEmpty())
            return {path, match.captured(2).toInt()};
    }
    return {decode(link), 0};
}

} // namespace

// Links in transcripts come from model output, so where they lead is decided here and not by
// the platform: text opens in the editor, viewer types open after a check, everything else is
// revealed, and URLs other than web and mail ask first.
void MainWindow::openTranscriptLink(const QString& link, bool diff) {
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
        previewRecordedTranscriptFile(QDir::cleanPath(path), location.line,
                                      !diff && transcriptFileAction(canonical) ==
                                                   TranscriptFileAction::View);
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
    const auto location = transcriptFileLocation(link);
    if (isRemoteFileLink(link) || isRemoteFileLink(location.path)) {
        statusBar()->showMessage(tr("Refused a link to a network location: %1").arg(link), 5000);
        return;
    }
    if (location.path.isEmpty()) {
        openTranscriptUrl(link);
        return;
    }
    const auto activePath = agentWorkspace_->activePath();
    const auto conversation = agentManager_->activeConversationId(activePath);
    if (conversation.isEmpty()) {
        statusBar()->showMessage(tr("This conversation has no verified access to the file."), 5000);
        return;
    }
    const auto path = location.path.startsWith(QStringLiteral("~/"))
                          ? QDir::home().filePath(location.path.mid(2))
                          : QDir::cleanPath(location.path);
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
                self->previewRecordedTranscriptFile(
                    outside, line, transcriptFileAction(outside) == TranscriptFileAction::View);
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

void MainWindow::previewRecordedTranscriptFile(const QString& path, int line, bool viewer) {
    const auto activePath = agentWorkspace_->activePath();
    const auto conversation = agentManager_->activeConversationId(activePath);
    if (conversation.isEmpty()) {
        statusBar()->showMessage(tr("This conversation has no verified access to the file."), 5000);
        return;
    }
    auto self = QPointer<MainWindow>(this);
    statusBar()->showMessage(tr("Loading file preview…"), 5000);
    agentManager_->executionWorktreeCommand(
        activePath, QStringLiteral("session.resource.read"), {{"path", path}, {"viewer", viewer}},
        [self, activePath, conversation, line, viewer](const QJsonObject& reply,
                                                       const QString& error) {
            if (!self || self->agentWorkspace_->activePath() != activePath ||
                self->agentManager_->activeConversationId(activePath) != conversation)
                return;
            if (!error.isEmpty() || !reply.value("ok").toBool()) {
                const auto message = reply.value("error_message").toString();
                self->statusBar()->showMessage(
                    !message.isEmpty() ? message
                                       : self->tr("Could not open the verified file preview."),
                    5000);
                return;
            }
            self->statusBar()->clearMessage();
            if (viewer) {
                const auto copy = reply.value("viewer_copy").toString();
                if (copy.isEmpty() || transcriptFileAction(copy) != TranscriptFileAction::View) {
                    self->statusBar()->showMessage(self->tr("Could not open the verified copy."),
                                                   5000);
                    return;
                }
                auto* dialog = new faifo::Dialog(self->tr("Open file outside the worktree?"), self);
                dialog->setObjectName(QStringLiteral("transcriptFileViewerConfirmation"));
                auto* text = new QLabel(self->tr("Open a copy of %1 with its default app?")
                                            .arg(reply.value("path").toString()));
                text->setTextFormat(Qt::PlainText);
                text->setWordWrap(true);
                dialog->setBody(text);
                auto* cancel =
                    dialog->addButton(self->tr("Cancel"), faifo::ButtonVariant::Secondary);
                cancel->setObjectName(QStringLiteral("cancelTranscriptFileViewer"));
                auto* open = dialog->addButton(self->tr("Open"), faifo::ButtonVariant::Primary);
                open->setObjectName(QStringLiteral("openTranscriptFileViewer"));
                connect(cancel, &faifo::Button::clicked, dialog, &faifo::Dialog::reject);
                connect(open, &faifo::Button::clicked, dialog, [self, dialog, copy] {
                    dialog->accept();
                    if (self && !QDesktopServices::openUrl(QUrl::fromLocalFile(copy)))
                        self->statusBar()->showMessage(
                            self->tr("Could not open the verified copy."), 5000);
                });
                connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
                dialog->open();
                cancel->setFocus();
                return;
            }
            auto* dialog = new faifo::Dialog(
                self->tr("%1 — Read only").arg(reply.value("path").toString()), self);
            dialog->setObjectName(QStringLiteral("transcriptFilePreview"));
            dialog->setCardWidth(690);
            connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
            auto* preview = new faifo::TextArea;
            preview->editor()->setReadOnly(true);
            preview->editor()->setAcceptRichText(false);
            preview->editor()->setPlainText(reply.value("content").toString());
            if (line > 0) {
                const auto block = preview->editor()->document()->findBlockByNumber(line - 1);
                if (block.isValid())
                    preview->editor()->setTextCursor(QTextCursor(block));
            }
            dialog->setBody(preview);
            auto* close = dialog->addButton(self->tr("Close"), faifo::ButtonVariant::Secondary);
            connect(close, &faifo::Button::clicked, dialog, &faifo::Dialog::reject);
            dialog->open();
        });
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
