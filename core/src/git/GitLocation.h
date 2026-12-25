#pragma once

#include "git/GitTypes.h"

#include <QMetaType>
#include <QObject>
#include <QString>
#include <QVector>

class QThread;

namespace faifocode {

// Which checkout a folder belongs to, in the few facts a label needs.
struct GitLocation final {
    QString path; // The folder that was asked about.
    QString root; // Its checkout's top folder; empty outside a repository.
    // The same folder as `path` spells it, which differs behind a symbolic link. Empty when `path`
    // does not go through it.
    QString enteredRoot;
    QString repository;
    QString worktree; // The checkout's folder name, for a linked worktree only.
    QString branch;   // Empty on a detached HEAD, and when statusKnown is false.
    QString head;     // The checked-out commit; "(initial)" before the first one.
    bool dirty{false};
    // Git named the checkout but could not say its branch and changes, for example because the
    // command timed out.
    bool statusKnown{false};

    [[nodiscard]] bool isRepository() const noexcept { return !root.isEmpty(); }
    friend bool operator==(const GitLocation&, const GitLocation&) = default;
};

// Answers where a folder is in Git, for callers that must never wait for a repository: a terminal
// asks while the user types. Everything that touches the folder happens in this object's own thread
// and in the git processes it starts there. Nothing is watched and nothing repeats: each answer
// comes from one question.
//
// A folder is asked about because a shell went there, not because the user chose to trust it, so
// the commands run no program its repository names (fsmonitor, filter drivers) and open no
// connection.
//
// `key` stands for whoever asks. A key has one question of each kind at a time: a new folder
// replaces the running question, and the same folder again is asked once more when it ends.
class GitLocationReader final : public QObject {
    Q_OBJECT

  public:
    // An empty executable finds git on PATH. The timeout applies to each git command.
    explicit GitLocationReader(QObject* parent = nullptr, const QString& gitExecutable = {},
                               int timeoutMilliseconds = 10000);
    ~GitLocationReader() override;

    // A key no one else has. Call it from the reader's own thread, like everything here.
    [[nodiscard]] quint64 newKey() { return ++lastKey_; }
    void locate(quint64 key, const QString& path);
    void listWorktrees(quint64 key, const QString& path);
    // Drops the key's questions. An answer that was already on its way still arrives.
    void forget(quint64 key);

  signals:
    // A folder outside any repository, a missing or empty path and a machine without Git all
    // answer with an empty root.
    void located(quint64 key, const faifocode::GitLocation& location);
    // The main checkout first, as Git lists them; empty outside a repository.
    void worktreesListed(quint64 key, const QString& path,
                         const QVector<faifocode::GitWorktree>& worktrees);

  private:
    class Worker;
    QThread* thread_{nullptr};
    Worker* worker_{nullptr};
    quint64 lastKey_{0};
};

} // namespace faifocode

Q_DECLARE_METATYPE(faifocode::GitLocation)
