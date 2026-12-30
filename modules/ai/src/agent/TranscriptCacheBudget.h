#pragma once

#include <QVariantMap>
#include <QVector>

#include <functional>
#include <vector>

// One memory budget for every transcript the interface keeps: the session rows of
// each manager and the message models of each view, across all windows. There is
// no limit on the number of conversations; when the total passes the budget the
// least recently used ones are released.
namespace faifocode::transcript_cache {

inline constexpr qsizetype budgetBytes = 512 * 1024 * 1024;
// Releasing stops here, so one more page does not start another round.
inline constexpr qsizetype lowWaterBytes = 448 * 1024 * 1024;

// Estimated heap held by transcript rows, including nested values.
[[nodiscard]] qsizetype estimatedBytes(const QVariantMap& row);
[[nodiscard]] qsizetype estimatedBytes(const QVector<QVariantMap>& rows);

// Recency shared by every holder.
[[nodiscard]] quint64 nextUse();

struct Entry final {
    quint64 lastUsed{0};
    qsizetype bytes{0};
    // Empty for a transcript that must stay: on screen, loading, or waiting for an answer.
    std::function<void()> release;
};
using Collector = std::function<void(std::vector<Entry>&)>;

// A holder of transcripts, listed for as long as it lives.
class Registration final {
  public:
    explicit Registration(Collector collect);
    ~Registration();
    Registration(const Registration&) = delete;
    Registration& operator=(const Registration&) = delete;

  private:
    quint64 id_{0};
};

[[nodiscard]] qsizetype totalBytes();
[[nodiscard]] qsizetype releaseTarget();
void enforce();
void setLimitsForTesting(qsizetype budget, qsizetype lowWater);

} // namespace faifocode::transcript_cache
