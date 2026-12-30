#include "app/RelayMachines.h"

#include "MachineBackend.h"
#include "machine/MachineCatalog.h"
#include "machine/MachineSidebar.h"
#include "remote/LinuxMachines.h"

#include <algorithm>

namespace faifocode {
namespace {

SidebarSection::State stateOf(const LinuxMachine& row) {
    if (LinuxMachineModel::hostAway(row, QDateTime::currentDateTime()))
        return SidebarSection::State::Offline;
    switch (row.state) {
    case LinuxMachine::State::Connected:
        return SidebarSection::State::Connected;
    case LinuxMachine::State::Connecting:
        return SidebarSection::State::Connecting;
    case LinuxMachine::State::Reconnecting:
        return SidebarSection::State::Reconnecting;
    case LinuxMachine::State::Offline:
        break;
    }
    return SidebarSection::State::Offline;
}

} // namespace

RelayMachines::RelayMachines(LinuxMachines& machines, QObject* parent)
    : QObject(parent), machines_(machines) {}

QHash<QString, QString> RelayMachines::follow() {
    QHash<QString, QString> renamed;
    QList<Machine> next;
    for (const LinuxMachine& row : machines_.model()->machines()) {
        if (row.route != LinuxMachine::Route::Relay || row.relayId.isEmpty())
            continue;
        const auto known = std::find_if(list_.begin(), list_.end(), [&row](const Machine& each) {
            return each.relayId == row.relayId;
        });
        Machine machine = known != list_.end() ? *known : Machine{.relayId = row.relayId};
        if (machine.catalog == nullptr) {
            machine.catalog = new MachineCatalog(this);
            connect(machine.catalog, &MachineCatalog::changed, this, &RelayMachines::changed);
        }
        if (!machine.id.isEmpty() && machine.id != row.id)
            renamed.insert(machine.id, row.id);
        machine.id = row.id;
        const auto state = stateOf(row);
        const QDateTime since = state == SidebarSection::State::Connected ? QDateTime{}
                                : machine.section.since.isValid() ? machine.section.since
                                                                  : QDateTime::currentDateTime();
        // The row keeps only a failure's text; while retrying, the route says why, as for SSH.
        const auto* backend = machines_.machineBackend(row.id);
        QString reason = row.errorText;
        if (reason.isEmpty())
            reason = LinuxMachineModel::presenceText(row, QDateTime::currentDateTime());
        if (reason.isEmpty() && state != SidebarSection::State::Connected && backend != nullptr)
            reason = backend->connectionReason();
        machine.section = {.id = row.id,
                           .name = row.name.isEmpty() ? row.id : row.name,
                           .route = SidebarSection::Route::Relay,
                           .state = state,
                           .reason = reason,
                           .since = since,
                           // A repository is added on the host itself, or over SSH.
                           .canAddRepository = false};
        next.append(machine);
    }
    for (const Machine& gone : std::as_const(list_))
        if (std::none_of(next.cbegin(), next.cend(),
                         [&gone](const Machine& each) { return each.catalog == gone.catalog; }))
            gone.catalog->deleteLater();
    list_ = next;
    // After the list is in place: binding a catalog may announce a change at once.
    for (const Machine& machine : std::as_const(next))
        machine.catalog->setBackend(machines_.machineBackend(machine.id));
    return renamed;
}

const MachineCatalog* RelayMachines::catalog(const QString& machineId) const {
    for (const Machine& machine : list_)
        if (machine.id == machineId)
            return machine.catalog;
    return nullptr;
}

std::optional<QVector<SidebarRepository>> RelayMachines::rows(const QString& machineId,
                                                              const QString& openSessionId) const {
    const auto* listed = catalog(machineId);
    if (listed == nullptr || listed->loading() ||
        (listed->state() != MachineCatalog::State::Connected &&
         listed->state() != MachineCatalog::State::Reconnecting))
        return std::nullopt;
    return machineSidebarRepositories(*listed, openSessionId);
}

} // namespace faifocode
