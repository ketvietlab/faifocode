#pragma once

#include "git/GitTypes.h"

#include <QMenu>
#include <QVector>

#include <functional>

namespace faifocode {

class GitLocationReader;

// "New Tab in Worktree": the checkouts of the repository a folder belongs to. It asks Git when the
// menu around it opens, so the list is usually there before the pointer reaches it, and fills in
// when the answer comes.
class WorktreeMenu final : public QMenu {
    Q_OBJECT

  public:
    // `directory` gives the current tab's folder each time the menu around this one opens.
    WorktreeMenu(GitLocationReader* reader, std::function<QString()> directory, QMenu* parent);
    ~WorktreeMenu() override;

  signals:
    void worktreeChosen(const QString& path);

  private:
    void ask();
    void list(const QVector<GitWorktree>& worktrees);
    void showNote(const QString& note);

    GitLocationReader* reader_;
    std::function<QString()> directory_;
    quint64 key_;
    QString path_;
};

// "Reveal in Finder" and its names elsewhere, and what it does.
[[nodiscard]] QString revealActionText();
void revealFolder(const QString& path);

} // namespace faifocode
