#pragma once

#include <QStringList>

namespace faifocode {
// Explicit assistant Markdown links only; no filesystem discovery or execution.
QStringList transcriptAtlasLinks(const QString& markdown);
} // namespace faifocode
