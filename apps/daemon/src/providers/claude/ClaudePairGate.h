#pragma once

#include "providers/claude/ClaudePairFolder.h"
#include "providers/compat/ProviderCompatibility.h"

#include <QObject>

#include <functional>
#include <memory>

namespace faifocode::daemon::claude {

// One look at what the user installed and at the Node the sidecar would run with.
struct Snapshot final {
    Inspection folders;
    // The sidecar needs Node 22: empty `nodeFound` with `nodeMissing` means there is none.
    bool nodeMissing{false};
    QString nodeFound;
    bool npmFound{true};

    [[nodiscard]] bool canRun() const { return !nodeMissing && folders.selected().isValid(); }
    // Why a turn cannot start, in the words providerErrorCode() reads.
    [[nodiscard]] QString problem() const;
};

// Looks at the folders off the main thread.
class PairGate final : public QObject {
  public:
    static constexpr int sidecarNodeMajor = 22;

    explicit PairGate(QObject* parent = nullptr);
    // Tests: another list, home and platform.
    void configure(PairList list, const QString& home, const QString& platform = {});
    // Tests: a machine without npm.
    void setNpmLookup(std::function<bool()> lookup) { npmLookup_ = std::move(lookup); }
    // `done` runs on this object's thread, never from inside check().
    void check(const QString& node, std::function<void(const Snapshot&)> done);

  private:
    struct NodeVersion final {
        QDateTime modified;
        QString version;
    };
    void inspectFolders(Snapshot snapshot, std::function<void(const Snapshot&)> done);

    PairList list_{PairList::builtIn()};
    QString home_;
    // Empty: looked up on PATH and where it is usually installed.
    std::function<bool()> npmLookup_;
    QString platform_{hostPlatform()};
    std::shared_ptr<DigestCache> digests_{std::make_shared<DigestCache>()};
    QHash<QString, NodeVersion> nodes_;
};

// What provider.runtime_status reports for Claude from a user's install.
[[nodiscard]] compat::Runtime runtimeFor(compat::Runtime runtime, const Snapshot& snapshot);

} // namespace faifocode::daemon::claude
