#pragma once

#include "workspace/AtlasIndex.h"

#include <QJsonObject>

namespace faifocode::machine_atlas {

// The bundles in a reply to `fs.find_bundles` for `root`, without those whose path is not below
// it. Their screens are counted but not listed.
[[nodiscard]] QVector<AtlasDescriptor> bundles(const QJsonObject& reply, const QString& root,
                                               const QString& machineId,
                                               const QString& machineName);

} // namespace faifocode::machine_atlas
