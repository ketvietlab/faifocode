#pragma once

#include <QString>
#include <QStringList>

namespace faifocode::machine_atlas {

// Why the files `names`, which a machine listed for one bundle, cannot be copied to this
// computer; empty when they can. Checked before anything is written.
//
// Two names this disk could take for one file are refused on every platform, without asking the
// disk: they differ only in case or only in Unicode form. `windows` adds the names Win32 reads as
// something else.
[[nodiscard]] QString refusedNames(const QStringList& names, bool windows);
[[nodiscard]] QString refusedNames(const QStringList& names);

// Whether `name` stays below the bundle: no empty part, "..", dotfile or absolute path.
[[nodiscard]] bool plainName(const QString& name);

// The form in which such names are equal.
[[nodiscard]] QString foldedName(const QString& name);

} // namespace faifocode::machine_atlas
