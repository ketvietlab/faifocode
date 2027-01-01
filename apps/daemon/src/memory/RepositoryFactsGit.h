#pragma once

#include "memory/LocalRepositoryScope.h"
#include "memory/RepositoryFacts.h"

namespace faifocode::daemon::repository_facts {

[[nodiscard]] std::optional<QByteArray> readTrackedWorkingFile(const Checkout& checkout,
                                                               const QString& relativePath);

[[nodiscard]] std::optional<Rendered> renderCheckout(const Checkout& checkout,
                                                     const QList<Source>& sources,
                                                     SourceError* error = nullptr);

} // namespace faifocode::daemon::repository_facts
