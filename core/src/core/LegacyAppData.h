#pragma once

#include <QString>

namespace faifocode {

// ADR 0141: where data lived before the FaifoCode rename, and how it moves. Remove the
// fallbacks one release after the rename.

// The data directory FaifoCode Pro shares with FaifoAgent:
// <GenericDataLocation>/Ketsuite/FaifoCode. Until the directory from before the rename
// (Ketsuite/KetPlus) has moved, that one, so nothing writes a second copy beside it.
[[nodiscard]] QString productDataDirectory();
[[nodiscard]] QString legacyProductDataDirectory();

// Moves Ketsuite/KetPlus to Ketsuite/FaifoCode when only the old one exists and no process
// holds the QLockFile at `busyLock`, a path inside the old directory (a running daemon's
// journal lock). On macOS and Linux the old path then links to the new one, so a path read
// before the move, or a build from before the rename, still reaches the data. Returns
// whether the data is now in the new directory.
bool moveLegacyProductDataDirectory(const QString& busyLock);

// Call right after main() sets the application's new organization and application name,
// before anything reads settings or per-application data. When the new settings store is
// empty, copies every key of the store the application used under its old names, with
// stored paths into the old per-application data directories rewritten; the old store
// stays for a downgrade. The old AppDataLocation and AppLocalDataLocation directories move
// to the new ones when those do not exist yet.
void importLegacyApplicationData(const QString& legacyOrganization,
                                 const QString& legacyApplication);

// Moves `from` to `to` when `from` is a directory and `to` does not exist, leaving a link
// at `from` where the platform has symbolic links. Returns whether it moved.
bool moveRenamedDirectory(const QString& from, const QString& to);

} // namespace faifocode
