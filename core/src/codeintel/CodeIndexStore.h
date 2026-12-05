#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QString>
#include <QStringList>

#include <optional>

namespace ketplus::codeintel {

// Where a source file sits in Git: its checkout and the clone the checkout belongs to.
struct RepositoryState final {
    QString worktreeRoot;  // `git rev-parse --show-toplevel`
    QString commonDir;     // `--git-common-dir`, shared by every worktree of the clone
    QString head;          // the checked-out commit
    QStringList ancestors; // `head` first, then its first-parent ancestors, nearest first
};

// Reads it with the Git CLI; blocks for up to a few seconds, so call it off the UI thread.
// Nothing when the file is not in a Git checkout or Git is missing.
[[nodiscard]] std::optional<RepositoryState> readRepositoryState(const QString& filePath,
                                                                 int ancestorLimit = 50);

// The Git blob id of `content` (`git hash-object`): what a manifest records for each file.
[[nodiscard]] QByteArray gitBlobId(const QByteArray& content);

// The project a file belongs to for indexing: the nearest directory up to the worktree root with
// a tsconfig.json, jsconfig.json or package.json, else the worktree root.
[[nodiscard]] QString projectRootFor(const QString& filePath, const QString& worktreeRoot);

// What an indexer run recorded beside its index (`manifest.json`).
struct IndexManifest final {
    int version{1};
    QString indexer; // `scip-typescript`
    QString indexerVersion;
    QString language; // `typescript`
    QString commit;   // HEAD when the run started
    QString project;  // project root relative to the worktree root; empty for the root
    QDateTime started;
    QDateTime finished;
    QHash<QString, QByteArray> files; // document path (as in the index) -> indexed blob id

    [[nodiscard]] QByteArray toJson() const;
    [[nodiscard]] static std::optional<IndexManifest> fromJson(const QByteArray& json);
};

// A ready index for a project at one commit.
struct IndexLocation final {
    QString directory;
    QString indexPath;
    IndexManifest manifest;
    bool exactCommit{false}; // false when it comes from an ancestor of HEAD
};

// The per-user store of SCIP indexes (ADR 0137): never in a repository or a worktree.
// `<root>/<repository id>/<commit>/<project key>/<language>.scip` with `manifest.json` beside it,
// and `sources/<blob id>` for files that were not committed when they were indexed. Worktrees of
// one clone share a repository id, so an index made in one serves all on the same commit.
class CodeIndexStore final {
  public:
    // The default root: `code-index` in the app's cache directory, or KETPLUS_CODE_INDEX_DIR.
    [[nodiscard]] static QString defaultRoot();
    explicit CodeIndexStore(QString root = defaultRoot());

    [[nodiscard]] const QString& root() const noexcept { return root_; }
    [[nodiscard]] static QString repositoryId(const QString& commonDir);
    [[nodiscard]] static QString projectKey(const QString& project);
    [[nodiscard]] QString directoryFor(const RepositoryState& repository, const QString& commit,
                                       const QString& project) const;

    // The index of the nearest commit in `repository.ancestors` that has one for `language`.
    [[nodiscard]] std::optional<IndexLocation>
    find(const RepositoryState& repository, const QString& project, const QString& language) const;

    // The text a manifest recorded for a file: from the store's copy, else from Git.
    [[nodiscard]] std::optional<QByteArray> indexedSource(const IndexLocation& location,
                                                          const RepositoryState& repository,
                                                          const QByteArray& blobId) const;

    // Total size in bytes, and removal of the oldest commits' indexes until the store fits in
    // `maxBytes`, never removing those in `keepCommits`.
    [[nodiscard]] qint64 sizeBytes() const;
    void prune(qint64 maxBytes, const QStringList& keepCommits) const;

  private:
    QString root_;
};

} // namespace ketplus::codeintel
