#include "storage/BackgroundTaskLedger.h"
#include "storage/LocalJournal.h"

namespace faifocode::daemon {
BackgroundTaskLedger LocalJournal::backgroundTasks() const {
    return BackgroundTaskLedger(database_, managedStartReplies_);
}

bool LocalJournal::initializeManagedTasks() {
    QString error;
    if (!backgroundTasks().initialize(&error)) {
        setError(error);
        return false;
    }
    return true;
}
} // namespace faifocode::daemon
