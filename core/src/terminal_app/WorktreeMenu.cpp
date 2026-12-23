#include "terminal_app/WorktreeMenu.h"

#include "git/GitLocation.h"
#include "terminal_app/TabLabel.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QUrl>

#include <utility>

namespace faifocode {

WorktreeMenu::WorktreeMenu(GitLocationReader* reader, std::function<QString()> directory,
                           QMenu* parent)
    : QMenu(QStringLiteral("New Tab in Worktree"), parent), reader_(reader),
      directory_(std::move(directory)), key_(reader->newKey()) {
    setToolTipsVisible(true);
    connect(parent, &QMenu::aboutToShow, this, &WorktreeMenu::ask);
    connect(reader_, &GitLocationReader::worktreesListed, this,
            [this](const quint64 key, const QString& path, const QVector<GitWorktree>& worktrees) {
                if (key == key_ && path == path_)
                    list(worktrees);
            });
    showNote(QStringLiteral("Looking for worktrees…"));
}

WorktreeMenu::~WorktreeMenu() { reader_->forget(key_); }

void WorktreeMenu::ask() {
    // The last list stays up while the same folder is asked about again.
    if (const QString path = directory_(); path != path_) {
        path_ = path;
        showNote(QStringLiteral("Looking for worktrees…"));
    }
    reader_->listWorktrees(key_, path_);
}

void WorktreeMenu::list(const QVector<GitWorktree>& worktrees) {
    clear();
    bool main = true;
    for (const GitWorktree& worktree : worktrees) {
        const bool linked = !std::exchange(main, false);
        // A bare repository has no files, and a prunable worktree's folder is gone.
        if (worktree.bare || worktree.prunable)
            continue;
        const QString folder = QFileInfo(worktree.path).fileName();
        QAction* action = addAction(
            menuEscaped(checkoutName(worktree.branch, worktree.head, linked ? folder : QString())));
        action->setToolTip(literalToolTip({plainName(QDir::toNativeSeparators(worktree.path))}));
        action->setData(worktree.path);
        action->setCheckable(true);
        action->setChecked(worktree.current);
        connect(action, &QAction::triggered, this, [this, action, path = worktree.path] {
            // The mark says where the tab is; choosing an entry opens another one.
            action->setChecked(!action->isChecked());
            emit worktreeChosen(path);
        });
    }
    if (isEmpty())
        showNote(QStringLiteral("Not in a Git repository"));
}

void WorktreeMenu::showNote(const QString& note) {
    clear();
    addAction(note)->setEnabled(false);
}

QString revealActionText() {
#if defined(Q_OS_MACOS)
    return QStringLiteral("Reveal in Finder");
#elif defined(Q_OS_WIN)
    return QStringLiteral("Reveal in Explorer");
#else
    return QStringLiteral("Reveal in File Manager");
#endif
}

void revealFolder(const QString& path) {
#if defined(Q_OS_MACOS)
    QProcess::startDetached(QStringLiteral("/usr/bin/open"), {QStringLiteral("-R"), path});
#else
    // Program output can name any path as the shell's folder; opening a file could run it.
    if (QFileInfo(path).isDir())
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
#endif
}

} // namespace faifocode
