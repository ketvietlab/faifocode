#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>

#include <functional>
#include <memory>
#include <utility>

namespace faifocode::daemon {

// ADR 0144 phase 3: the `search.*` operations behind a machine window's Search and Quick Open.
// Like `fs.*` they are for the owner on the daemon's local socket only; SessionHost refuses them
// on every other route.
//
// `search.start` names a registered worktree and begins a search on a worker thread, with the
// file listing, globs and matching core/ uses for a window on its own disk. `search.next` hands
// out what was found in pages that fit a frame, waiting briefly when there is nothing yet.
// Asking again for the same cursor repeats the page, so a request replayed after a reconnect
// loses nothing. `search.cancel` stops it, and so does a client that stops asking.
class OwnerWorkspaceSearch final : public QObject {
    Q_OBJECT

  public:
    using Reply = std::function<void(const QJsonObject&)>;

    struct Limits final {
        int files{200'000};
        int matches{10'000};
        // Everything one search may hand out, as JSON.
        qint64 resultBytes{32 * 1024 * 1024};
        // What `git ls-files` may print before the listing is cut.
        qint64 listingBytes{64 * 1024 * 1024};
        int searches{8};
        int runMs{60'000};
        // A search nobody asks about for this long is dropped.
        int idleMs{30'000};
        // How long `search.next` waits for something to hand out.
        int waitMs{1'000};
    };

    explicit OwnerWorkspaceSearch(QObject* parent = nullptr);
    OwnerWorkspaceSearch(const Limits& limits, QObject* parent);
    // Stops every search and waits for the workers.
    ~OwnerWorkspaceSearch() override;

    [[nodiscard]] static bool handles(const QString& type);
    // `roots` are the registered worktrees, read only by `search.start`.
    void handle(const QString& type, const QJsonObject& payload, const QStringList& roots,
                Reply done);
    // Runs on the worker between listing the files and reading them.
    void setListedForTest(std::function<void()> listed) { listedForTest_ = std::move(listed); }
    [[nodiscard]] int activeSearches() const { return static_cast<int>(searches_.size()); }

  private:
    struct Search;
    using SearchPointer = std::shared_ptr<Search>;

    [[nodiscard]] QJsonObject start(const QJsonObject& payload, const QStringList& roots);
    void next(const QJsonObject& payload, Reply done);
    void cancel(const QString& id);
    // Answers the waiting `search.next` when there is a page or nothing more will come; with
    // `evenIfEmpty`, answers it regardless.
    void answer(const SearchPointer& search, bool evenIfEmpty = false);
    void expire(const SearchPointer& search);
    void dropIdle();
    // From a worker: something was found, or the search ended.
    void wake(const SearchPointer& search);
    void append(const SearchPointer& search, const QJsonValue& item, qint64 bytes);
    void finish(const SearchPointer& search, bool truncated);

    Limits limits_;
    std::function<void()> listedForTest_;
    QHash<QString, SearchPointer> searches_;
    QTimer idleTimer_;
    QThreadPool workers_;
};

} // namespace faifocode::daemon
