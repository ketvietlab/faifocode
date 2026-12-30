// What the Connections rows say for these machines: "name · route · state".
#pragma once

#include "remote/LinuxMachineModel.h"

#include <QStringList>

namespace faifocode::testing {

inline QStringList rowLabels(const LinuxMachineModel& model, const QStringList& ids) {
    QStringList labels;
    for (const QString& id : ids)
        if (const auto* machine = model.machine(id))
            labels.append(QStringList{machine->name, LinuxMachineModel::routeText(machine->route),
                                      machine->error == LinuxMachine::Error::None
                                          ? LinuxMachineModel::stateText(machine->state)
                                          : QStringLiteral("Needs attention")}
                              .join(QStringLiteral(" · ")));
    return labels;
}

} // namespace faifocode::testing
