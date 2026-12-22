#pragma once

#include <QStringList>

#include <optional>

namespace faifocode {
// Explicit assistant Markdown links only; no filesystem discovery or execution.
QStringList transcriptAtlasLinks(const QString& markdown);
// The file a transcript link names, as a path on this computer: a relative or absolute path, a
// drive path or a local file URL. Nothing for any other address, a query or a fragment.
std::optional<QString> localLinkPath(const QString& link);
} // namespace faifocode
