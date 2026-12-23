#pragma once

#include "workspace/OwnerWorkspaceFiles.h"
#include "workspace/WorktreeDirectories.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QTimer>

#include <functional>
#include <memory>
#include <utility>

namespace faifocode::daemon {

class DirectoryWatcher;

// ADR 0144: what one machine window shows, watched for changes made by anything on the machine.
// The window names the folders its Explorer lists, the files its editors hold and the checkout
// its Source Control shows. LocalIpcServer keeps one of these per connection and deletes it with
// the connection, so nothing stays watched for a window that is gone.
//
// `fs.watch` {path, directories, files, git, reread} replaces the whole set; `fs.unwatch` clears
// it. An entry the request adds is reported when it is no longer as this connection read it; not
// with `reread`, which says the window reads everything after the reply.
// Notices, sent to that connection only:
//   fs.changed      {path, directories, files, git}: read these again. No content is sent.
//   fs.watch.state  {path, state, message}: whether the checkout's Git status is covered:
//                   "watching", "limited" (the inotify allowance is used up) or "unavailable".
class OwnerWorkspaceWatch final : public QObject {
    Q_OBJECT

  public:
    static constexpr int maximumShownDirectories = 2'000;
    static constexpr int maximumFiles = 1'000;
    // Folders of one checkout watched for its Git status.
    static constexpr int maximumWorktreeDirectories = 8'192;
    // A burst is reported once it pauses, or at the latest after `longestDelayMs`.
    static constexpr int quietMs = 200;
    static constexpr int longestDelayMs = 1'000;

    explicit OwnerWorkspaceWatch(QObject* parent = nullptr);
    ~OwnerWorkspaceWatch() override;

    [[nodiscard]] static bool handles(const QString& type);
    // `roots` are the registered checkouts, as for OwnerWorkspaceFiles.
    [[nodiscard]] QJsonObject handle(const QString& type, const QJsonObject& payload,
                                     const QStringList& roots);
    [[nodiscard]] int watchedDirectories() const;

    // The window reads an entry first and asks to watch it later, however slow the connection is.
    // The connection's fs.read, fs.read_part and fs.list are therefore remembered with the state
    // the entry had before it was read, and compared once it is watched. A part that asks for a
    // length only samples the file to tell its type, so what a tab holds is not from it.
    [[nodiscard]] static bool reads(const QString& type, const QJsonObject& payload);
    // Empty when there is no such entry.
    [[nodiscard]] static QByteArray entryState(const QString& path);
    void rememberRead(const QString& path, const QByteArray& state);
    // Whether the connection can take a change notice now. Until it can, changes are merged into
    // the next one, so a client that stopped reading never has them pile up.
    void setReady(std::function<bool()> ready) { ready_ = std::move(ready); }
    // Runs after the entries were resolved and before their folders are watched; tests only.
    void setBeforeArmForTest(std::function<void()> hook) { beforeArm_ = std::move(hook); }
    // Runs before each folder is watched; tests only.
    void setBeforeAddForTest(std::function<void()> hook) { beforeAdd_ = std::move(hook); }

  signals:
    void notice(const QString& type, const QJsonObject& payload);

  private:
    enum class GitState { Off, Scanning, Watching, Limited, Unavailable };

    [[nodiscard]] QJsonObject watch(const QJsonObject& payload, const QStringList& roots);
    void clear();
    void clearGit();
    // Finds what the entries of the last request lead to now.
    void resolveShown();
    // Whether an entry leads elsewhere than resolveShown() found, or gets there another way.
    [[nodiscard]] bool pathsMoved() const;
    // The same for the entries that pass through one of `steps`.
    [[nodiscard]] bool pathsMoved(const QSet<QString>& steps) const;
    [[nodiscard]] bool moved(const QString& entry) const;
    // Resolves the entries again and reports those that lead elsewhere since.
    void followPaths();
    // Watches the wanted directories that are not watched yet and drops the others. What they
    // hold is reported as changed, except the `fresh` entries of a request. False when the limit
    // was reached for what the window shows.
    [[nodiscard]] bool arm(const QSet<QString>& fresh = {});
    // Whether `directory`, resolved before, still leads there or at least into a checkout. A folder
    // on the way may have been replaced by a link since, which a watch would follow.
    [[nodiscard]] bool leadsInside(const QString& directory) const;
    // Reports the `fresh` entries that changed after they were read, or may have.
    void reportChangedSinceRead(const QSet<QString>& fresh);
    void setGitState(GitState state, const QString& message);
    void scan();
    void scanned(const WorktreeDirectories& result);
    void changed(const QString& directory, const QString& name, bool listing, bool isDirectory);
    void lost(const QString& directory);
    void everythingChanged();
    void schedule();
    void flush();

    // What an entry led to, empty when that is outside, and every entry on the way.
    struct Way {
        QString target;
        QStringList steps;
    };

    std::function<bool()> ready_;
    std::function<void()> beforeArm_;
    std::function<void()> beforeAdd_;
    std::unique_ptr<DirectoryWatcher> watcher_;
    // The checkouts as the last request found them.
    OwnerWorkspaceFiles access_{QStringList{}};
    QString root_;
    // Watched path to the paths the window used for it, which may pass through a link.
    QHash<QString, QSet<QString>> shown_;
    QHash<QString, QSet<QString>> files_;
    QSet<QString> fileDirectories_;
    // The entries of the last request, as the window named them.
    QStringList requestedDirectories_;
    QStringList requestedFiles_;
    // Replacing a folder or link on the way to an entry says nothing in the folder the entry was
    // in, so every folder on the way is watched, from the checkout down.
    QHash<QString, Way> ways_;
    QSet<QString> steps_;
    QSet<QString> stepDirectories_;
    // The steps something happened to since. Most are files saved by a rename, which lead where
    // they did: only the entries that pass through them are looked at, not everything that is
    // shown.
    QSet<QString> touchedSteps_;
    bool resolveAgain_{false};
    // State of the entries read and not watched yet, by the path the window used.
    QHash<QString, QByteArray> readStates_;

    GitState gitState_{GitState::Off};
    QString gitDirectory_;
    QSet<QString> worktree_;
    // Bumped when the checkout changes, so a scan of the previous one is dropped.
    quint64 generation_{0};
    bool scanning_{false};
    bool rescan_{false};

    QSet<QString> changedDirectories_;
    QSet<QString> changedFiles_;
    bool gitChanged_{false};
    QTimer flushTimer_;
    QElapsedTimer waiting_;
};

} // namespace faifocode::daemon
