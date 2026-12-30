#include "DaemonClient.h"
#include "agent/AgentWorkspaceView.h"
#include "app/MachineFileSystem.h"
#include "app/MachineTranscriptLink.h"
#include "app/MainWindow.h"
#include "app/TranscriptFileType.h"
#include "app/WorkbenchHost.h"
#include "editor/EditorWidget.h"
#include "editor/ImageView.h"
#include "git/GitService.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QStatusBar>

namespace faifocode {

QStringList MainWindow::machineWorktrees() const {
    QStringList worktrees = machineRepositoryByWorktree_.keys();
    if (!workspaceRoot_.isEmpty())
        worktrees.append(workspaceRoot_);
    return worktrees;
}

// ADR 0144: links in a machine's transcript lead to the machine's files, read by its daemon.
// Nothing here checks a path on This Mac.
void MainWindow::openMachineTranscriptLink(const QString& link, const bool diff) {
    const QString executionRoot =
        agentWorkspace_->activePath().isEmpty() ? workspaceRoot_ : agentWorkspace_->executionPath();
    const auto target =
        resolveMachineTranscriptLink(link, executionRoot, machineWorktrees(), machine_.name);
    switch (target.kind) {
    case MachineTranscriptLink::Kind::Refused:
        statusBar()->showMessage(target.reason, 6000);
        return;
    case MachineTranscriptLink::Kind::Url:
        if (!diff)
            openTranscriptUrl(link);
        return;
    case MachineTranscriptLink::Kind::File:
        break;
    }
    if (diff)
        openTranscriptFile(target.path, true);
    else
        openMachineFile(target.path, target.line, true);
}

// The daemon answered session.resource.resolve: the worktree the event ran in and the path
// inside it. It must lead there as text; the daemon checks links on its disk when it is read.
void MainWindow::openMachineRecordedFile(const QJsonObject& resolved, const int line) {
    const QString root = resolved.value("worktree_path").toString();
    const QString relative = resolved.value("path").toString();
    const QString path = QDir::cleanPath(root + QLatin1Char('/') + relative);
    if (!root.startsWith(QLatin1Char('/')) || relative.isEmpty() ||
        relative.startsWith(QLatin1Char('/')) || machineWorktreeOf(path, {root}).isEmpty() ||
        relative.split(QLatin1Char('/')).contains(QStringLiteral(".git"), Qt::CaseInsensitive)) {
        statusBar()->showMessage(tr("The recorded file is missing or outside the source worktree."),
                                 6000);
        return;
    }
    openMachineFile(path, line, false);
}

void MainWindow::openMachineFile(const QString& path, const int line,
                                 const bool followFileContext) {
    if (!MachineFileSystem::supportedBy(machine_.daemon.data())) {
        refuseOnMachine(tr("Opening files"), machine_.daemon && machine_.daemon->isReady()
                                                 ? tr("Update FaifoEngine on this machine.")
                                                 : tr("%1 is not connected.").arg(machine_.name));
        return;
    }
    // Each question waits for the machine, and the window can close meanwhile.
    const QPointer<MainWindow> self(this);
    const auto status = machineFiles_->stat(path);
    if (!self)
        return;
    const QString name = QFileInfo(path).fileName();
    QString refusal;
    if (!status.ok)
        refusal = status.error;
    else if (!status.exists)
        refusal = tr("File not found on %1: %2").arg(machine_.name, path);
    else if (status.directory)
        refusal = tr("%1 is a folder. Open a file inside it.").arg(path);
    if (refusal.isEmpty() && !ImageView::namesImage(path)) {
        const auto sample = machineFiles_->sample(path);
        if (!self)
            return;
        if (!sample.ok)
            refusal = sample.error;
        else if (!isTranscriptText(name, sample.bytes))
            refusal = tr("%1 is not text or an image, so it cannot be shown here.").arg(name);
    }
    if (!refusal.isEmpty()) {
        statusBar()->showMessage(refusal, 6000);
        return;
    }
    if (followFileContext)
        openTranscriptFile(path, false);
    else
        openFile(path);
    if (!self)
        return;
    if (auto* editor = currentEditor();
        line > 0 && editor && gitPathForWindow(editor->document().filePath()) == path)
        editor->goToLine(line);
}

// The checkout a machine's file belongs to becomes the window's file context, as a local one does.
void MainWindow::openMachineCheckoutFile(const QString& path, const bool diff) {
    if (diff) {
        const auto reason = machineGitUnavailableReason();
        if (!reason.isEmpty()) {
            refuseOnMachine(tr("Changes"), reason);
            return;
        }
    }
    const QString target = QDir::cleanPath(path);
    QStringList worktrees = machineWorktrees();
    if (agentWorkspace_ != nullptr)
        worktrees.append(agentWorkspace_->executionPath());
    const QString checkout = machineWorktreeOf(target, worktrees);
    if (checkout.isEmpty()) {
        statusBar()->showMessage(
            tr("This file is outside the worktrees on %1: %2").arg(machine_.name, target), 6000);
        return;
    }
    if (diff) {
        pendingTranscriptDiff_ = target;
        pendingTranscriptDiffRoot_ = checkout;
    }
    if (gitPathForWindow(fileContextRoot_.isEmpty() ? workspaceRoot_ : fileContextRoot_) !=
        checkout)
        setFileContextWorktree(checkout);
    if (!diff) {
        openFile(target);
    } else if (gitPathForWindow(git_->snapshot().repositoryRoot) == checkout) {
        pendingTranscriptDiff_.clear();
        requestFileDiff(target);
    }
    // Otherwise updateGitSnapshot opens the diff once Git on the machine has answered.
}

bool MainWindow::opensAsImage(const QString& absolutePath) const {
    // A machine's file is judged by its name; This Mac's by its content too.
    return machine_.isRemote() ? ImageView::namesImage(absolutePath)
                               : ImageView::canShow(absolutePath);
}

ImageView* MainWindow::loadImageView(const QString& absolutePath, bool* openAsText) {
    auto* view = new ImageView(this);
    view->setFileSystem(machineFiles_);
    QString error;
    const QPointer<MainWindow> self(this);
    const bool loaded = view->load(absolutePath, &error);
    if (!self)
        return nullptr;
    if (loaded)
        return view;
    view->deleteLater();
    // An SVG that does not draw is still text to edit, as on This Mac.
    if (machine_.isRemote() && absolutePath.endsWith(QLatin1String(".svg"), Qt::CaseInsensitive)) {
        *openAsText = true;
        return nullptr;
    }
    ask([this, error] {
        QMessageBox::critical(host_->dialogParent(), QStringLiteral("Unable to open file"), error);
    });
    return nullptr;
}

void MainWindow::reloadImageView(ImageView* view) {
    QString error;
    const QPointer<MainWindow> self(this);
    if (!view->reload(&error) && self && machine_.isRemote())
        statusBar()->showMessage(error, 6000);
}

} // namespace faifocode
