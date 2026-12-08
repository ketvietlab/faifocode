#pragma once

#include <QByteArray>

#include <optional>

namespace faifocode {

// How a file indents, read from its own lines. A file that indents with tabs keeps the
// configured tab width; one that indents with spaces gets the step most of its lines use.
struct DetectedIndentation final {
    bool useTabs{false};
    // Zero when the file uses tabs: the editor's own tab width applies.
    int width{0};

    bool operator==(const DetectedIndentation&) const = default;
};

// Nothing when the file has too few indented lines to tell, so the editor keeps its settings.
[[nodiscard]] std::optional<DetectedIndentation> detectIndentation(const QByteArray& text);

} // namespace faifocode
