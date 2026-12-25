#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

class QFile;
class QFileInfo;
class QObject;

namespace faifocode::daemon {

struct WorkspaceFileScope final {
    QString ownerSubjectId;
    QString workspaceId;
    QString machineId;
    QString repositoryId;
    QString worktreeId;
    QString rootPath;
};

// Read-only, revision-fenced access to a registered worktree. Public replies never contain
// rootPath.
class ReadOnlyWorkspaceFiles final {
  public:
    static constexpr int maximumTreeEntries = 200;
    // Tree requests above this bound return oversized before pagination.
    static constexpr int maximumTreeCandidates = 10'000;
    static constexpr int maximumSearchResults = 100;
    static constexpr qsizetype maximumFileBytes = 512 * 1024;
    static constexpr qsizetype maximumDiffBytes = 512 * 1024;
    static constexpr qint64 maximumDiffSourceBytes = 32 * 1024 * 1024;
    static constexpr qsizetype maximumSearchFileBytes = 512 * 1024;
    // Dirty files larger than this are fingerprinted by metadata (size, mtime, ctime, inode)
    // instead of content, and content hashing stops once the per-revision budget is spent.
    static constexpr qint64 maximumRevisionHashFileBytes = 1024 * 1024;
    static constexpr qint64 maximumRevisionHashTotalBytes = 32 * 1024 * 1024;

    // Hardened argument prefix and environment for every daemon git invocation: a repository's
    // own config must not be able to run commands (core.fsmonitor) or take locks.
    [[nodiscard]] static QStringList hardenedGitArguments(const QString& worktree);
    // Downloads of objects a partial clone lacks run programs its configuration names, so they
    // are blocked. Allowed is only for a command the user asks for.
    enum class Downloads { Blocked, Allowed };
    [[nodiscard]] static QProcessEnvironment
    hardenedGitEnvironment(Downloads downloads = Downloads::Blocked);

    // Live recomputes the revision with git before and after every read. Published trusts a
    // request revision the caller already matched to one it published for this worktree, and
    // serves the worktree as it is now under that revision.
    enum class RevisionFence { Live, Published };

    explicit ReadOnlyWorkspaceFiles(WorkspaceFileScope scope,
                                    RevisionFence fence = RevisionFence::Live);

    // Blocking: spawns git and reads files. Never call on the daemon's main thread; use
    // revisionAsync() there.
    [[nodiscard]] QString revision(QString* errorCode = nullptr) const;
    using RevisionCallback = std::function<void(const QString& revision, const QString& error)>;
    // Computes revision() on QThreadPool::globalInstance() and invokes callback on context's
    // thread. The callback is dropped if context is destroyed first.
    static void revisionAsync(WorkspaceFileScope scope, QObject* context,
                              RevisionCallback callback);
    [[nodiscard]] QJsonObject tree(const QJsonObject& request) const;
    [[nodiscard]] QJsonObject search(const QJsonObject& request) const;
    [[nodiscard]] QJsonObject file(const QJsonObject& request) const;
    [[nodiscard]] QJsonObject diff(const QJsonObject& request) const;
    // Validates an absolute selector, permitting only inert dot components and fixed
    // system aliases. Live requests and events also verify the current canonical target.
    [[nodiscard]] static QString recordedFileSelector(const QString& absolutePath);
    [[nodiscard]] static QString canonicalRecordedFile(const QString& absolutePath);
    [[nodiscard]] static QJsonObject readRecordedFile(const QString& canonicalPath);
    // The bytes of one image beneath the root, for a phone that opened it from the file tree.
    // Not revision-fenced: an image is shown as it is on disk now, and the reply is a preview,
    // never a basis for an edit. Needs only scope.rootPath. Returns an error code, or empty.
    static constexpr qsizetype maximumImageBytes = 16 * 1024 * 1024;
    [[nodiscard]] QString readImage(const QString& relativePath, QByteArray* bytes) const;

  private:
    [[nodiscard]] bool scopeMatches(const QJsonObject& request) const;
    [[nodiscard]] QString resolved(const QString& relativePath, QString* errorCode) const;
    [[nodiscard]] QJsonObject fencedError(const QString& code) const;
    [[nodiscard]] QByteArray git(const QStringList& arguments, int maximumBytes,
                                 QString* errorCode) const;
    // hardenedGitEnvironment plus an empty override for every configured filter driver, so a
    // repository's clean/smudge/process filter never runs during status or diff. Empty when the
    // drivers cannot be read.
    [[nodiscard]] std::optional<QProcessEnvironment> readEnvironment() const;
    // Whether the root or a parent holds a `.git`, so a failing Git query is an error rather
    // than a plain folder.
    [[nodiscard]] bool insideRepository() const;
    // Where the root sits below the top of its worktree: empty at the top, else ending in '/'.
    // `git status` names paths from the top; every other path here is relative to the root.
    [[nodiscard]] QString rootPrefix(QString* errorCode) const;
    // Empty when a paired device may see this path; otherwise permission_denied (git-ignored or
    // a secret) or unavailable (the ignore policy could not be evaluated).
    [[nodiscard]] QString exposureError(const QString& relativePath) const;
    // The same rules on the names the file system stores for the open file, which may not be
    // the spelling that opened it. Every read of content asks both.
    [[nodiscard]] QString openedExposureError(const QFile& source,
                                              const QString& relativePath) const;
    // The name rules alone (.git and secrets) on the stored names, without asking Git.
    // Otherwise `storedName` gets the stored relative path where the system gives one.
    [[nodiscard]] bool opensWithheldName(const QFile& source, QString* storedName) const;
    // The relative path the rules read for a listed entry: the stored one for an entry on
    // disk, whatever spelling Qt or Git reports. Empty when the entry may not be listed.
    [[nodiscard]] QString listedName(const QFileInfo& info) const;
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    // `systemPath`, as the system spells an entry below the root, relative to the root; empty
    // when it is not below it.
    [[nodiscard]] QString storedRelativePath(const QString& systemPath) const;
#endif
    // The paths Git ignores, from one `check-ignore` run. Empty outside a repository; nullopt
    // when Git cannot evaluate the policy.
    [[nodiscard]] std::optional<QStringList> ignoredPaths(const QStringList& relativePaths) const;
    // The diff of one path between HEAD and the checked, open file, or its deletion when
    // `checked` is null. Git never reads the path in the worktree for it.
    [[nodiscard]] QByteArray patchAgainstHead(const QString& relativePath, QFile* checked,
                                              QString* errorCode) const;
    [[nodiscard]] QString startRevision(const QString& expected) const;
    [[nodiscard]] bool finishRevision(const QString& expected, QJsonObject* result) const;

    WorkspaceFileScope scope_;
    RevisionFence fence_;
    QString canonicalRoot_;
    mutable std::optional<QStringList> filterDrivers_;
};

} // namespace faifocode::daemon
