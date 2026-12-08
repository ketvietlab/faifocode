#pragma once

#include <QString>

namespace faifocode::file_transfer {

// A name for a copy of `name` that `directory` does not have yet: "notes copy.txt", then
// "notes copy 2.txt", as Finder names copies.
[[nodiscard]] QString availableCopyName(const QString& directory, const QString& name);

// True when `path` is `folder` itself or inside it, so moving `folder` there would recurse.
[[nodiscard]] bool isSameOrInside(const QString& path, const QString& folder);

struct Result final {
    bool ok{false};
    // The file or folder that now exists, when ok.
    QString path;
    QString error;
};

// Copies a file or a whole folder into `directory`. A name already there gets a copy name.
[[nodiscard]] Result copyInto(const QString& source, const QString& directory);

// Moves a file or folder into `directory`, keeping its name. Refuses when the name is taken
// there, or when a folder would move into itself. Across volumes the entry is copied and
// the original removed only after the copy completed.
[[nodiscard]] Result moveInto(const QString& source, const QString& directory);

} // namespace faifocode::file_transfer
