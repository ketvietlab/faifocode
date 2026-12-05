#pragma once

#include <QByteArray>
#include <QList>

#include <optional>

namespace ketplus::codeintel {

// Maps line numbers of an older text to a newer one by a line diff, so positions an index
// recorded can be found in an edited buffer. Lines inside a changed block have no counterpart.
class LineMap final {
  public:
    // Gives up (every lookup answers nothing) when the texts differ by more than `maxEdits`
    // inserted or deleted lines, which bounds time and memory.
    LineMap(const QByteArray& older, const QByteArray& newer, int maxEdits = 1000);

    [[nodiscard]] bool valid() const noexcept { return valid_; }
    // The newer line for an older one, or nothing when the line changed or the diff gave up.
    [[nodiscard]] std::optional<int> toNewer(int olderLine) const;
    // The older line for a newer one.
    [[nodiscard]] std::optional<int> toOlder(int newerLine) const;

  private:
    bool valid_{false};
    QList<int> olderToNewer_; // -1 where the line has no counterpart
    QList<int> newerToOlder_;
};

} // namespace ketplus::codeintel
