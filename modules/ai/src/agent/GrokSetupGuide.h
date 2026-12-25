#pragma once

#include <QJsonObject>
#include <QVariantMap>

namespace faifocode::provider_setup {
// Setup steps for a missing or signed-out Grok Build; empty for states the shared guide words.
// `remote` picks the device-code sign-in, which needs no browser on the engine's machine.
[[nodiscard]] QVariantMap grokGuide(const QJsonObject& provider, const QJsonObject& turnError,
                                    bool remote);
} // namespace faifocode::provider_setup
