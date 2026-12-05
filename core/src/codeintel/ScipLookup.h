#pragma once

#include "codeintel/CodeIndexStore.h"
#include "codeintel/HoverContent.h"
#include "codeintel/ScipIndex.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QString>

#include <chrono>
#include <memory>
#include <mutex>

namespace ketplus::codeintel {

// The answer of a SCIP lookup for a position in a buffer.
struct ScipHoverResult final {
    enum class Status {
        found,    // `content` holds the hover
        notFound, // the index has nothing at that position
        noIndex,  // no index for the file's project at HEAD or a near ancestor
        notInGit, // the file is not in a Git checkout
    };
    Status status{Status::notFound};
    HoverContent content;
    bool stale{false};   // the buffer differs from the text that was indexed
    QString commit;      // the commit the index was made at
    QString projectRoot; // absolute
};

// Finds hovers in the per-user index store (ADR 0137) for buffers of any worktree. It keeps the
// indexes it opened and closes each one after `idleRelease` without use. Thread-safe: hover runs
// it on a worker thread.
class ScipLookup final {
  public:
    explicit ScipLookup(QString storeRoot = CodeIndexStore::defaultRoot(),
                        std::chrono::milliseconds idleRelease = std::chrono::minutes(10));

    // `line` is 0-based and `utf16Column` counts UTF-16 units in that line of `buffer`.
    [[nodiscard]] ScipHoverResult hoverAt(const QString& filePath, const QByteArray& buffer,
                                          int line, int utf16Column);

    // Indexes kept open, and their total file size.
    [[nodiscard]] int openIndexCount() const;
    [[nodiscard]] qint64 openIndexBytes() const;
    // Drops what was read about Git checkouts, so the next lookup reads HEAD again.
    void forgetRepositories();
    // Closes indexes unused for longer than the idle release time, or all of them.
    void releaseIdle(bool all = false);

    // The language key the store uses for a file: `typescript` for TypeScript and JavaScript.
    [[nodiscard]] static QString languageFor(const QString& filePath);

    // The process-wide instance editors share.
    [[nodiscard]] static ScipLookup& shared();

  private:
    struct OpenIndex final {
        std::shared_ptr<ScipIndex> index;
        qint64 lastUsedMs{0};
    };
    struct CachedRepository final {
        RepositoryState state;
        qint64 readMs{0};
    };

    [[nodiscard]] std::optional<RepositoryState> repositoryFor(const QString& filePath);
    [[nodiscard]] std::shared_ptr<ScipIndex> indexAt(const QString& path);

    CodeIndexStore store_;
    std::chrono::milliseconds idleRelease_;
    QElapsedTimer clock_;
    mutable std::mutex mutex_;
    QHash<QString, OpenIndex> indexes_;             // index path -> open index
    QHash<QString, CachedRepository> repositories_; // directory -> state read from Git
};

} // namespace ketplus::codeintel
