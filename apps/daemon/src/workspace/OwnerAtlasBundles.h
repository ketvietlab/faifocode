#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace faifocode::daemon {

// The Atlas bundles (`*.ketatlas` folders) of this machine's checkouts, for the owner's window on
// another computer (`fs.bundles/1`, ADR "A Linux machine's Atlas is shown from a private copy").
// SessionHost admits the owner's local socket only and runs these off its own thread.
//
// Nothing is written or started. Only regular files are listed or read; no link is followed in
// any part of the path, also when one takes the place of a folder while the bundle is walked.
class OwnerAtlasBundles final {
  public:
    struct Limits final {
        int files{4'000};
        qint64 bundleBytes{64 * 1024 * 1024};
        qint64 fileBytes{16 * 1024 * 1024}; // What fs.read_part reads at most.
        int entries{20'000};                // Visited, including those left out.
        int depth{32};
        // The names of a listing as JSON, so that it fits one reply frame with 4,000 digests.
        qsizetype nameBytes{448 * 1024};
        qsizetype foundBytes{768 * 1024}; // The bundles of one fs.find_bundles reply.
    };
    static constexpr int maximumReadFiles = 64;
    static constexpr qint64 maximumReadBytes = 512 * 1024;

    [[nodiscard]] static bool handles(const QString& type);
    // `roots` are the registered checkouts, as for OwnerWorkspaceFiles.
    [[nodiscard]] static QJsonObject run(const QStringList& roots, const QString& type,
                                         const QJsonObject& payload, const Limits& limits);
    [[nodiscard]] static QJsonObject run(const QStringList& roots, const QString& type,
                                         const QJsonObject& payload) {
        return run(roots, type, payload, Limits{});
    }
};

} // namespace faifocode::daemon
