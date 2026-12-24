#include "app/MachineFileSystem.h"
#include "app/MachineWatch.h"
#include "app/MainWindow.h"

#include "DaemonClient.h"
#include "editor/DiskChangePrompt.h"
#include "editor/EditorWidget.h"
#include "editor/ImageView.h"
#include "git/GitService.h"

#include <QPointer>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>

#include <utility>

namespace faifocode {

// ADR 0144: a machine window shows changes made on the machine without Refresh.
void MainWindow::setupMachineWatch() {
    machineWatch_ = new MachineWatch(machine_.daemon.data(), this);
    connect(machineWatch_, &MachineWatch::directoryChanged, machineFiles_,
            &MachineFileSystem::directoryChanged);
    connect(machineWatch_, &MachineWatch::gitChanged, this, [this] { git_->scheduleRefresh(0); });
    connect(machineWatch_, &MachineWatch::fileChanged, this, [this](const QString& path) {
        machineChangedFiles_.insert(path);
        machineFileTimer_->start();
    });
    // The window's Git status starts over on its own when the connection is ready again.
    connect(machineWatch_, &MachineWatch::everythingChanged, this, [this] {
        emit machineFiles_->contentsUnknown();
        for (const auto* editor : machineEditors())
            machineChangedFiles_.insert(editor->document().filePath());
        for (const auto* view : machineImageViews())
            machineChangedFiles_.insert(view->filePath());
        machineFileTimer_->start();
    });
    connect(machineWatch_, &MachineWatch::unavailable, this,
            [this](const QString& reason) { statusBar()->showMessage(reason, 15'000); });

    machineFileTimer_ = new QTimer(this);
    machineFileTimer_->setSingleShot(true);
    machineFileTimer_->setInterval(0);
    connect(machineFileTimer_, &QTimer::timeout, this, &MainWindow::refreshNextMachineFile);

    machineWatchTimer_ = new QTimer(this);
    machineWatchTimer_->setSingleShot(true);
    machineWatchTimer_->setInterval(0);
    connect(machineWatchTimer_, &QTimer::timeout, this, &MainWindow::updateMachineWatch);
    connect(machineFiles_, &MachineFileSystem::directoriesShown, machineWatch_,
            &MachineWatch::setDirectories);
    // Every tab reads its file when it opens, and Save As and Rename write one.
    connect(machineFiles_, &MachineFileSystem::fileUsed, machineWatchTimer_,
            qOverload<>(&QTimer::start));
    connect(git_, &GitService::snapshotChanged, machineWatchTimer_, qOverload<>(&QTimer::start));
    followMachineAtlases();
}

QList<EditorWidget*> MainWindow::machineEditors() const {
    QList<EditorWidget*> editors;
    for (const auto* tabs : {tabs_, agentDetailTabs_}) {
        for (int index = 0; tabs != nullptr && index < tabs->count(); ++index) {
            auto* editor = qobject_cast<EditorWidget*>(tabs->widget(index));
            if (editor != nullptr && !editor->document().isUntitled())
                editors.append(editor);
        }
    }
    return editors;
}

QList<ImageView*> MainWindow::machineImageViews() const {
    QList<ImageView*> views;
    for (const auto* tabs : {tabs_, agentDetailTabs_}) {
        for (int index = 0; tabs != nullptr && index < tabs->count(); ++index) {
            if (auto* view = qobject_cast<ImageView*>(tabs->widget(index)))
                views.append(view);
        }
    }
    return views;
}

void MainWindow::updateMachineWatch() {
    QStringList files;
    for (const auto* editor : machineEditors())
        files.append(editor->document().filePath());
    for (const auto* view : machineImageViews())
        files.append(view->filePath());
    machineWatch_->setFiles(files);
    machineWatch_->setCheckout(fileContextRoot_.isEmpty() ? workspaceRoot_ : fileContextRoot_);
    watchMachineAtlases();
}

// Reading a file waits for the machine with user input held back, so files are read one at a
// time and typing gets its turn in between.
void MainWindow::refreshNextMachineFile() {
    if (machineChangedFiles_.isEmpty() || readingOpenFiles_)
        return;
    const QString path = *machineChangedFiles_.cbegin();
    machineChangedFiles_.erase(machineChangedFiles_.cbegin());
    // The same file can be open in the Explorer's tabs and in Agent Workspace. A read runs an
    // event loop, in which a tab or this window may close.
    const QPointer<MainWindow> self(this);
    QList<QPointer<EditorWidget>> editors;
    for (auto* editor : machineEditors())
        if (editor->document().filePath() == path)
            editors.append(editor);
    QList<QPointer<ImageView>> images;
    for (auto* view : machineImageViews())
        if (view->filePath() == path)
            images.append(view);
    readingOpenFiles_ = true;
    for (const auto& editor : std::as_const(editors)) {
        // A tab with unsaved text keeps it, and saving it asks first. An unloaded tab reads its
        // file when it is shown.
        if (!editor || editor->document().filePath() != path || editor->isHibernated() ||
            editor->document().isModified())
            continue;
        // A file deleted on the machine keeps its last text.
        (void)editor->refreshFromDisk();
    }
    // An image that is gone or no longer draws keeps its last picture, as on This Mac.
    for (const auto& view : std::as_const(images))
        if (view)
            (void)view->reload();
    if (self)
        finishReadingOpenFiles();
}

void MainWindow::refreshOpenFiles() {
    if (readingOpenFiles_) {
        openFilesDue_ = true;
        return;
    }
    const QPointer<MainWindow> self(this);
    readingOpenFiles_ = true;
    disk_change::refreshCleanTabs(tabs_);
    if (self)
        finishReadingOpenFiles();
}

// What was asked for meanwhile gets its turn.
void MainWindow::finishReadingOpenFiles() {
    readingOpenFiles_ = false;
    if (std::exchange(openFilesDue_, false))
        openFilesTimer_->start();
    if (!machineChangedFiles_.isEmpty())
        machineFileTimer_->start();
}

} // namespace faifocode
