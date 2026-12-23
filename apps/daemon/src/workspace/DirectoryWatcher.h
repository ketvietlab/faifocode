#pragma once

#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <utility>

namespace faifocode::daemon {

// Watches single directories, never their subfolders. Linux uses inotify directly:
// QFileSystemWatcher does not report that a file in a watched directory was written, and turns
// into a polling thread when the account has no inotify instance left. Other systems use
// QFileSystemWatcher, which is enough for a development build of the daemon.
//
// All instances share one budget, so several windows cannot take the account's whole inotify
// allowance from its other programs. Use it from one thread.
class DirectoryWatcher : public QObject {
    Q_OBJECT

  public:
    static constexpr int maximumDirectories = 16'384;

    enum class Added {
        Yes,
        // The path is not a directory this account can read.
        Missing,
        // The account's inotify allowance or the shared budget is used up.
        Limit,
    };

    [[nodiscard]] static std::unique_ptr<DirectoryWatcher> create();
    // Lowers the shared budget; tests only. Zero restores maximumDirectories.
    static void setBudgetForTest(int directories);
    // After dropped events: `order` gets the folders before they are put in order to be watched
    // again, `beforeAdd` runs before each of them. Tests only.
    struct RenewHooks {
        std::function<void(QStringList&)> order;
        std::function<void()> beforeAdd;
    };
    static void setRenewHooksForTest(RenewHooks hooks) { renewHooks_ = std::move(hooks); }
    // Directories watched by every instance together.
    [[nodiscard]] static int total();

    [[nodiscard]] virtual Added add(const QString& directory) = 0;
    virtual void remove(const QString& directory) = 0;
    [[nodiscard]] virtual bool contains(const QString& directory) const = 0;
    [[nodiscard]] virtual QStringList directories() const = 0;
    // A file whose content changes must be reported. Its directory's watch covers that on Linux.
    virtual void setFiles(const QStringList& files) = 0;

  signals:
    // `name` in `directory` was written, or created, removed or renamed when `listing` is set.
    // An empty name says only that something in the directory changed.
    void changed(const QString& directory, const QString& name, bool listing, bool isDirectory);
    // The directory was removed, renamed or unmounted; it is no longer watched.
    void lost(const QString& directory);
    // Events were dropped: anything may have changed.
    void overflowed();

  protected:
    DirectoryWatcher() = default;
    [[nodiscard]] static bool takeBudget();
    static void returnBudget(int directories);
    static inline RenewHooks renewHooks_;
};

} // namespace faifocode::daemon
