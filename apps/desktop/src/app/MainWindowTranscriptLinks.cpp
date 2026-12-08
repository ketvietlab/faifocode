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
    const auto localPath = [&executionRoot](const QString& value) {
        const QUrl url(value);
        if (url.isLocalFile())
            return url.toLocalFile();
        if (QDir::isAbsolutePath(value))
            return value;
        if (!url.scheme().isEmpty())
            return QString{};
        const QString decodedPath = url.path(QUrl::FullyDecoded);
        return decodedPath.startsWith(QStringLiteral("~/"))
                   ? QDir::home().filePath(decodedPath.mid(2))
                   : QDir(executionRoot).filePath(decodedPath);
    };
    static const QRegularExpression sourceLocation(QStringLiteral(R"(^(.+?):(\d+)(?::\d+)?$)"));
    const auto locationMatch = sourceLocation.match(link);
    QString path = locationMatch.hasMatch() ? localPath(locationMatch.captured(1)) : QString{};
    if (path.isEmpty())
        path = localPath(link);
    if (path.isEmpty()) {
        if (!diff)
            openTranscriptUrl(link);
        return;
    }
    if (isRemoteFileLink(path)) {
        statusBar()->showMessage(
            QStringLiteral("Refused a link to a network location: %1").arg(path), 5000);
        return;
    }
    const QString canonical = normalizedPath(path);
    if (!transcriptPathInWorktree(canonical, executionRoot)) {
        previewRecordedTranscriptFile(QDir::cleanPath(path), locationMatch.captured(2).toInt(),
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
    const TranscriptFileAction action = transcriptFileAction(path);
    if (action == TranscriptFileAction::Reveal) {
        // Folders, apps and executables are shown, never launched from a link.
        file_reveal::reveal(path);
        statusBar()->showMessage(QStringLiteral("Revealed instead of opening: %1").arg(path), 4000);
    } else if (action == TranscriptFileAction::View) {
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
            statusBar()->showMessage(QStringLiteral("Could not open: %1").arg(link), 3000);
        }
    } else if (action == TranscriptFileAction::Edit) {
        openTranscriptFile(path, false);
        // `file.ts:42` lands on its line.
        if (locationMatch.hasMatch() &&
            path == normalizedPath(localPath(locationMatch.captured(1)))) {
            if (auto* editor = currentEditor())
                editor->goToLine(locationMatch.captured(2).toInt());
        }
    } else {
        statusBar()->showMessage(QStringLiteral("File not found: %1").arg(link), 3000);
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
