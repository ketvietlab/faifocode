#include "TranscriptVisibility.h"

namespace faifocode::remote::transcript_visibility {
namespace {
constexpr auto kServer = "faifocode_agents";
bool isAgentsServer(const QString& name) { return name == QLatin1String(kServer); }

QString itemType(const QJsonObject& payload, const QJsonObject& item) {
    return item.value(QStringLiteral("type"))
        .toString(payload.value(QStringLiteral("item_type")).toString());
}
} // namespace

bool internalTool(const QJsonObject& item) {
    const QString server = item.value(QStringLiteral("server")).toString();
    // Cursor names the server in the call's ACP input, beside a display title.
    if (isAgentsServer(server) || isAgentsServer(item.value(QStringLiteral("arguments"))
                                                     .toObject()
                                                     .value(QStringLiteral("providerIdentifier"))
                                                     .toString()))
        return true;
    const QString tool =
        item.value(QStringLiteral("tool")).toString(item.value(QStringLiteral("name")).toString());
    return server.isEmpty() &&
           tool.startsWith(QStringLiteral("mcp__%1__").arg(QLatin1String(kServer)));
}

bool statusOnly(const QJsonObject& item) {
    return item.value(QStringLiteral("type")).toString() == QStringLiteral("reasoning") &&
           item.value(QStringLiteral("statusOnly")).toBool();
}

bool hidden(const QString& eventType, const QJsonObject& payload) {
    if (eventType == QStringLiteral("tasks.changed"))
        return true;
    if (eventType != QStringLiteral("item.started") &&
        eventType != QStringLiteral("item.completed") &&
        eventType != QStringLiteral("item.updated"))
        return false;
    const QJsonObject item = payload.value(QStringLiteral("item")).toObject();
    const QString type = itemType(payload, item);
    // A thought reported only as a state (Claude, ACP) has nothing to show as a row.
    if (statusOnly(item))
        return true;
    if (type != QStringLiteral("mcpToolCall") && type != QStringLiteral("dynamicToolCall"))
        return false;
    // An item journaled flat keeps its tool beside the payload's other fields.
    return internalTool(item.isEmpty() ? payload : item);
}

} // namespace faifocode::remote::transcript_visibility
