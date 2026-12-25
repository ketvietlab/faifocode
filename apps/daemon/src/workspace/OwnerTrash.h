#pragma once

#include <QString>

#include <functional>

namespace faifocode::daemon {

/// Moves one file or symbolic link to the account's Trash. Qt handles the usual cases; on Linux a
/// file on another filesystem, whose top folder the account cannot write, goes to the Trash in the
/// account's home instead. `mayRemove` is asked right before the original of a copied file is
/// removed. On failure the file is where it was.
bool moveFileToTrash(const QString& path, const std::function<bool()>& mayRemove);
using FileToTrash = std::function<bool(const QString&, const std::function<bool()>&)>;

/// The same for a file or a folder that the owner picked, without a version to compare. Returns
/// an empty string, or why the item was not moved. A folder that has to be copied is refused when
/// it is large, changes meanwhile, or holds something that cannot be copied and removed.
QString moveItemToTrash(const QString& path);

#if defined(Q_OS_LINUX)
/// The fallback above: copies `path` into `<dataHome>/Trash` as the freedesktop.org Trash
/// specification lays it out, then removes the original.
bool copyFileToTrash(const QString& path, const QString& dataHome,
                     const std::function<bool()>& mayRemove);

struct TrashLimits {
    qint64 entries{5000};
    qint64 bytes{64LL * 1024 * 1024};
};

/// Copies a file or a whole folder, renames the original aside in its own folder, then removes only
/// what was copied. Each entry is compared with what was copied right before it is removed; a
/// changed one stays, and so does the rest, back under its own name unless that is taken by then.
/// The hooks are for tests: `beforeRemoval` runs after the copy, `beforeEntry` before each entry
/// is compared, with its path at that time.
QString copyItemToTrash(const QString& path, const QString& dataHome, const TrashLimits& limits,
                        const std::function<void()>& beforeRemoval = {},
                        const std::function<void(const QString&)>& beforeEntry = {});
#endif

} // namespace faifocode::daemon
