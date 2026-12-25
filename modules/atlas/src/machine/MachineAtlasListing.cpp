#include "machine/MachineAtlasListing.h"

#include <QDir>
#include <QJsonArray>

namespace faifocode::machine_atlas {

QVector<AtlasDescriptor> bundles(const QJsonObject& reply, const QString& root,
                                 const QString& machineId, const QString& machineName) {
    const QString suffix = QStringLiteral("/atlas.json");
    const QString top = root.endsWith(u'/') ? root : root + u'/';
    QVector<AtlasDescriptor> found;
    const auto entries = reply.value("bundles").toArray();
    for (const auto& value : entries) {
        const auto bundle = value.toObject();
        AtlasDescriptor atlas;
        atlas.relativePath = bundle.value("path").toString();
        // A machine's path is only compared as text (ADR 0144).
        atlas.path = top + atlas.relativePath;
        if (!atlas.relativePath.endsWith(suffix) || QDir::cleanPath(atlas.path) != atlas.path ||
            !atlas.path.startsWith(top))
            continue;
        atlas.directory = atlas.path.chopped(suffix.size());
        atlas.workspaceRoot = root;
        atlas.title = bundle.value("title").toString();
        atlas.description = bundle.value("description").toString();
        atlas.screenCount = bundle.value("screens").toInt();
        atlas.flowCount = bundle.value("flow_count").toInt();
        atlas.modified = bundle.value("modified").toInteger();
        atlas.size = bundle.value("size").toInteger();
        const auto flows = bundle.value("flows").toArray();
        for (const auto& entry : flows) {
            const auto flow = entry.toObject();
            atlas.flows.append({flow.value("id").toString(), flow.value("title").toString(),
                                flow.value("screens").toInt()});
        }
        atlas.machineId = machineId;
        atlas.machineName = machineName;
        found.append(atlas);
    }
    return found;
}

} // namespace faifocode::machine_atlas
