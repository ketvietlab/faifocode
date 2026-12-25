#pragma once

#include <QString>

#include <atomic>

namespace faifocode::daemon::downloads {

struct ExtractOptions final {
    // Leading path components dropped from every entry (npm archives: "package/").
    int stripComponents{0};
    // The archive fails once its files hold more than this.
    qint64 maximumBytes{0};
    int maximumEntries{200000};
    const std::atomic_bool* cancelled{nullptr};
};

// Unpacks a .tar.gz into `destination`, which must be empty. Refused: an absolute path, "..",
// a name Windows would read as another, a link that leaves the directory, anything written
// through a link, a hard link or device, a second entry for one file, and more than
// maximumBytes. On false the caller removes `destination`.
[[nodiscard]] bool extractTarGz(const QString& archive, const QString& destination,
                                const ExtractOptions& options, QString* error);

} // namespace faifocode::daemon::downloads
