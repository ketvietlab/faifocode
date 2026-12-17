#include "workspace/ExplorerPanel.h"

#include "ui/MessageDialog.h"
#include "workspace/FileTransfer.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QKeyEvent>
#include <QMimeData>
#include <QTreeView>
#include <QUrl>

#include <functional>
#include <utility>

namespace faifocode {
namespace {

// Drops go through the panel, which moves or copies with FileTransfer, rather than through
// QFileSystemModel, which copies no folders and reports no moves.
class ExplorerModel final : public QFileSystemModel {
  public:
    using DropHandler = std::function<bool(const QMimeData*, Qt::DropAction, const QString&)>;

    ExplorerModel(DropHandler handler, QObject* parent)
        : QFileSystemModel(parent), handler_(std::move(handler)) {}

    bool dropMimeData(const QMimeData* data, const Qt::DropAction action, int, int,
                      const QModelIndex& parent) override {
        if (data == nullptr || !data->hasUrls())
            return false;
        // A drop on a file lands in that file's folder.
        const QFileInfo target(filePath(parent));
        const QString directory =
            target.isDir() ? target.absoluteFilePath() : target.absolutePath();
        return handler_(data, action, directory);
    }

    [[nodiscard]] Qt::DropActions supportedDropActions() const override {
        return Qt::CopyAction | Qt::MoveAction;
    }

  private:
    DropHandler handler_;
};

QStringList localPaths(const QMimeData* data) {
    QStringList paths;
    if (data == nullptr)
        return paths;
    for (const QUrl& url : data->urls()) {
        if (url.isLocalFile())
            paths.append(QDir::cleanPath(url.toLocalFile()));
    }
    return paths;
}

} // namespace

QFileSystemModel* ExplorerPanel::createModel() {
    return new ExplorerModel(
        [this](const QMimeData* data, const Qt::DropAction action, const QString& directory) {
            const QString target = directory.isEmpty() ? rootPath_ : directory;
            // Holding Option (Ctrl elsewhere) copies; a plain drag inside the tree moves.
            return transferInto(localPaths(data), action == Qt::MoveAction, target);
        },
        this);
}

void ExplorerPanel::copySelectedToClipboard(const bool cut) {
    const QString path = selectedPath();
    if (onMachine() || path.isEmpty() || path == rootPath_)
        return;
    auto* data = new QMimeData;
    data->setUrls({QUrl::fromLocalFile(path)});
    data->setText(path);
    QApplication::clipboard()->setMimeData(data);
    // Pasting this path again moves it; anything else on the clipboard is copied.
    cutPath_ = cut ? path : QString();
}

bool ExplorerPanel::canPaste() const {
    return !onMachine() && !rootPath_.isEmpty() &&
           !localPaths(QApplication::clipboard()->mimeData()).isEmpty();
}

void ExplorerPanel::pasteFromClipboard() {
    const QStringList paths = localPaths(QApplication::clipboard()->mimeData());
    if (onMachine() || paths.isEmpty() || rootPath_.isEmpty())
        return;
    const bool move = !cutPath_.isEmpty() && paths == QStringList{cutPath_};
    if (transferInto(paths, move, targetDirectory()) && move) {
        // A cut is pasted once; the clipboard then holds a path that is gone.
        cutPath_.clear();
        QApplication::clipboard()->clear();
    }
}

bool ExplorerPanel::transferInto(const QStringList& paths, const bool move,
                                 const QString& directory) {
    if (onMachine() || paths.isEmpty() || !QFileInfo(directory).isDir())
        return false;
    QStringList errors;
    QString last;
    for (const QString& path : paths) {
        const auto result = move ? file_transfer::moveInto(path, directory)
                                 : file_transfer::copyInto(path, directory);
        if (!result.ok) {
            errors.append(result.error);
            continue;
        }
        if (move && QDir::cleanPath(path) != QDir::cleanPath(result.path))
            emit pathRenamed(path, result.path);
        last = result.path;
    }
    if (!last.isEmpty())
        revealPath(last);
    if (!errors.isEmpty()) {
        message_dialog::warning(this, move ? QStringLiteral("Move") : QStringLiteral("Copy"),
                                errors.join(QLatin1Char('\n')));
    }
    return errors.isEmpty();
}

bool ExplorerPanel::handleClipboardKey(QKeyEvent* event) {
    if (event->matches(QKeySequence::Copy)) {
        copySelectedToClipboard(false);
    } else if (event->matches(QKeySequence::Cut)) {
        copySelectedToClipboard(true);
    } else if (event->matches(QKeySequence::Paste)) {
        pasteFromClipboard();
    } else {
        return false;
    }
    return true;
}

} // namespace faifocode
