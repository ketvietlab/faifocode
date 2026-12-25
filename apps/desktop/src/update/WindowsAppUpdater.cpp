// SPDX-License-Identifier: MPL-2.0
// Windows (ADR 2026-12-08): the Store package updates through the Store; the ZIP is replaced by
// hand.
#include "update/AppUpdater.h"

#include "update/StoreAppUpdater.h"

#include "Relauncher.h"
#include "StoreUpdates.h"
#include "UpdatePreferences.h"

#include <memory>

namespace faifocode {

AppUpdater* createPlatformAppUpdater(QObject* parent) {
    if (!store::runsFromStorePackage())
        return AppUpdater::createExternal(AppUpdater::ExternalUpdates::PortableArchive, parent);
    auto updates = store::createStoreUpdates();
    auto relauncher = store::createRelauncher();
    if (!updates || !relauncher)
        return AppUpdater::createExternal(AppUpdater::ExternalUpdates::MicrosoftStore, parent);
    return new StoreAppUpdater(std::move(updates), std::move(relauncher),
                               std::make_unique<store::UpdatePreferences>(), parent);
}

} // namespace faifocode
