#pragma once

#include "machine/MachineAtlasCopy.h"

#include <QHash>
#include <QObject>
#include <QStringList>

#include <memory>

namespace faifocode {

// The open Atlases of every Linux machine. A tab, the Builder and the browser viewer of one
// bundle share one copy, which goes away with the last of them.
class MachineAtlasCopies final : public QObject {
    Q_OBJECT

  public:
    using CopyPointer = std::shared_ptr<MachineAtlasCopy>;

    explicit MachineAtlasCopies(QObject* parent = nullptr);
    static MachineAtlasCopies* instance();

    // How to ask a machine. A window sets it for its machine; copies made before use it too.
    void setRoute(const QString& machineId, MachineAtlasCopy::Call call);
    void setConnected(const QString& machineId, bool connected);
    [[nodiscard]] bool isConnected(const QString& machineId) const;

    // The copy of `atlas`, started if there is none.
    [[nodiscard]] CopyPointer open(const AtlasDescriptor& atlas);
    [[nodiscard]] CopyPointer find(const QString& atlasId) const;

    struct WatchSet final {
        QStringList directories;
        QStringList files;
    };
    // The folders and files of this machine's open bundles, within these limits. A folder
    // reports what is added to or removed from it, not a file written in place, so files count
    // too. A copy that does not fit is followed only when it lies in `checkout`, whose Git
    // status is watched as well, or not at all; `following` is whether anything is reported.
    [[nodiscard]] WatchSet watchSet(const QString& machineId, const QString& checkout,
                                    bool following, int maximumDirectories, int maximumFiles);

    void noteChanged(const QString& machineId, const QString& path);
    void noteGitChanged(const QString& machineId, const QString& checkout);
    void noteEverythingChanged(const QString& machineId);

  signals:
    // What to watch on this machine changed.
    void watchChanged(const QString& machineId);

  private:
    struct Machine final {
        MachineAtlasCopy::Call call;
        bool connected{false};
    };
    [[nodiscard]] QList<CopyPointer> of(const QString& machineId) const;

    QHash<QString, Machine> machines_;
    QHash<QString, std::weak_ptr<MachineAtlasCopy>> copies_;
    // The copies watched only through the Git status of their checkout.
    QSet<QString> partly_;
};

} // namespace faifocode
