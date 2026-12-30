#pragma once

#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarSection.h"

#include <QHash>
#include <QList>
#include <QObject>

#include <optional>

namespace faifocode {

class LinuxMachines;
class MachineCatalog;

// specs/003: the machines reached through the Relay, each listed from a catalog of its own, so
// all of them show their repositories and conversations at once. This includes an SSH machine
// while the Relay stands in for it.
class RelayMachines final : public QObject {
    Q_OBJECT

  public:
    explicit RelayMachines(LinuxMachines& machines, QObject* parent = nullptr);

    struct Machine {
        // The Relay's name for the host: it stays while the machine id changes.
        QString relayId;
        QString id;
        SidebarSection section;
        MachineCatalog* catalog{nullptr};
    };

    // Reads the machines as they are now. Returns the ids that changed, old to new.
    QHash<QString, QString> follow();
    [[nodiscard]] const QList<Machine>& machines() const { return list_; }
    // Null for a machine that is not reached through the Relay.
    [[nodiscard]] const MachineCatalog* catalog(const QString& machineId) const;
    // The machine's rows; empty while there is nothing newer than what a sidebar already shows.
    [[nodiscard]] std::optional<QVector<SidebarRepository>>
    rows(const QString& machineId, const QString& openSessionId) const;

  signals:
    // A machine's repositories or conversations changed.
    void changed();

  private:
    LinuxMachines& machines_;
    QList<Machine> list_;
};

} // namespace faifocode
