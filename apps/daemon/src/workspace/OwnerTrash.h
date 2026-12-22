#pragma once

#include <QString>

#include <functional>

namespace faifocode::daemon {

/// Moves one file or symbolic link to the account's Trash. Qt handles the usual cases; on Linux a
/// file on another filesystem, whose top folder the account cannot write, goes to the Trash in the
/// account's home instead. `unchanged` is asked right before the original of a copied file is
/// removed. On failure the file is where it was.
bool moveFileToTrash(const QString& path, const std::function<bool()>& unchanged);

#if defined(Q_OS_LINUX)
/// The fallback above: copies `path` into `<dataHome>/Trash` as the freedesktop.org Trash
/// specification lays it out, then removes the original.
bool copyFileToTrash(const QString& path, const QString& dataHome,
                     const std::function<bool()>& unchanged);
#endif

} // namespace faifocode::daemon
