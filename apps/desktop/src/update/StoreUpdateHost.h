// What StoreAppUpdater needs of the running application (ADR 2026-12-08).
#pragma once

namespace faifocode {

class StoreAppUpdater;

// Connects the Store updater to this application's windows and to FaifoEngine. Does nothing
// when the process-wide updater is another one.
void connectStoreUpdater();

} // namespace faifocode
