#include "StoreUpdates.h"

#include "Relauncher.h"

#include <QVersionNumber>

namespace faifocode::store {

QString newerProductVersion(const int major, const int minor, const int patch,
                            const QString& current) {
    const QVersionNumber found{major - 1, minor, patch};
    if (major < 1 || QVersionNumber::compare(found, QVersionNumber::fromString(current)) <= 0)
        return {};
    return found.toString();
}

#if !defined(Q_OS_WIN)
bool runsFromStorePackage() { return false; }
std::unique_ptr<StoreUpdates> createStoreUpdates() { return nullptr; }
void setReopenAfterUpdate(bool) {}
int otherProcessesOfThisProgram() { return 0; }
void openStoreUpdatesPage() {}
std::unique_ptr<Relauncher> createRelauncher(ProcessSpawner) { return nullptr; }
#endif

} // namespace faifocode::store
