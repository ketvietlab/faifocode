#pragma once

#include <QJsonObject>
#include <QVariantMap>

namespace faifocode::provider_setup {
// Platform is explicit for deterministic setup-guide coverage on all supported hosts.
[[nodiscard]] QVariantMap copilotGuide(const QJsonObject& provider, const QJsonObject& turnError,
                                       const QString& platform);
} // namespace faifocode::provider_setup
