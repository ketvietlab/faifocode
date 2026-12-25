#pragma once

#include "providers/downloads/ToolList.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QString>
#include <QStringList>

namespace faifocode::daemon::downloads {

// Lowercase hex, empty when the file cannot be read.
[[nodiscard]] QByteArray fileDigest(const QString& path, QCryptographicHash::Algorithm algorithm);

// tree_sha256: one SHA-256 over "<path>\0<size>\0<sha256>\n" of every file under `directory`,
// in the byte order of the UTF-8 relative paths. Empty when the tree holds a link or a file that
// cannot be read, so such a tree matches no list.
[[nodiscard]] QByteArray treeDigest(const QString& directory);

// Mach-O on macOS, PE on Windows; always false on Linux, where nothing is code-signed.
[[nodiscard]] bool isNativeCode(const QString& path);

// Whether `path` is validly signed by one of `signers` (macOS Team IDs, Windows publishers).
[[nodiscard]] bool signedByAny(const QString& path, const QStringList& signers);

// ADR install step 7: the executable is signed when `signers` is set, and every other native
// file is signed or pinned. `root` is the unpacked package.
[[nodiscard]] bool signaturesAccepted(const QString& root, const Package& package, QString* error);

// ADR install step 8, before anything from the archive runs: the executable, the pinned files
// and the tree are those of the list.
[[nodiscard]] bool digestsAccepted(const QString& root, const Package& package, QString* error);

} // namespace faifocode::daemon::downloads
