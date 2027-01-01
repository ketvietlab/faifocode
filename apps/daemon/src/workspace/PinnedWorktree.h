#pragma once

#include <QByteArray>
#include <QString>

#include <memory>

namespace faifocode::daemon {

// A registered worktree held open for one search. What is read through it is a regular file of
// the folder that was checked, with no symbolic link on the way, even when the worktree, a folder
// in it or the file is replaced by a link afterwards.
class PinnedWorktree final {
  public:
    // `canonicalRoot` as registered. Null when that path now leads somewhere else.
    [[nodiscard]] static std::shared_ptr<const PinnedWorktree> open(const QString& canonicalRoot);
    ~PinnedWorktree();
    PinnedWorktree(const PinnedWorktree&) = delete;
    PinnedWorktree& operator=(const PinnedWorktree&) = delete;

    // Whether the registered path still names the folder held here.
    [[nodiscard]] bool inPlace() const;
    // Reads a whole file of at most `maximumBytes`. False when it is larger, missing, not a
    // regular file or behind a symbolic link.
    [[nodiscard]] bool read(const QString& relativePath, qint64 maximumBytes,
                            QByteArray* bytes) const;

    [[nodiscard]] bool readSingleLink(const QString& relativePath, qint64 maximumBytes,
                                      QByteArray* bytes, QByteArray* stamp,
                                      bool* oversized = nullptr, bool* missing = nullptr) const;

  private:
    PinnedWorktree(QString root, int directory);

    QString root_;
    int directory_{-1}; // Unix only.
};

} // namespace faifocode::daemon
