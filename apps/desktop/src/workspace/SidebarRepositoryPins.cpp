#include "workspace/SidebarRepositoryPins.h"

#include "SidebarRepository.h"
#include "workspace/SidebarRepositoryOrder.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>

namespace faifocode {
namespace {

const auto kPinnedName = QStringLiteral("pinnedRepositories");

} // namespace

QString SidebarRepositoryPins::key(const QString& path, const QString& machineId) {
    // Another machine's path says nothing about this computer's folders.
    if (machineId != sidebar_machine::kThisComputer)
        return QDir::cleanPath(path);
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return followJunctions(canonical.isEmpty() ? QDir::cleanPath(path) : canonical);
}

void SidebarRepositoryPins::load() {
    const QStringList stored =
        QSettings().value(sidebar_machine::settingKey(machine_, kPinnedName)).toStringList();
    paths_.clear();
    for (const QString& path : stored) {
        // A repository that was moved or deleted is dropped, without asking.
        if (path.isEmpty() ||
            (machine_ == sidebar_machine::kThisComputer && !QFileInfo(path).isDir()))
            continue;
        const QString pinned = key(path, machine_);
        if (!paths_.contains(pinned))
            paths_.append(pinned);
    }
    if (paths_ != stored)
        save();
}

int SidebarRepositoryPins::order(const QString& path) const {
    if (path.isEmpty() || paths_.isEmpty())
        return -1;
    return static_cast<int>(paths_.indexOf(key(path, machine_)));
}

void SidebarRepositoryPins::pin(const QString& path) {
    const QString pinned = key(path, machine_);
    if (pinned.isEmpty() || paths_.contains(pinned))
        return;
    paths_.append(pinned);
    save();
}

void SidebarRepositoryPins::unpin(const QString& path) {
    if (paths_.removeAll(key(path, machine_)) > 0)
        save();
}

void SidebarRepositoryPins::arrange(const QStringList& shown) {
    // As stored now: another window may have pinned or unpinned since this one read them.
    load();
    QStringList pinned = shown;
    pinned.removeIf([this](const QString& path) { return !paths_.contains(path); });
    paths_ = sidebar_order::rearranged(paths_, pinned);
    save();
}

void SidebarRepositoryPins::save() const {
    if (paths_.isEmpty())
        QSettings().remove(sidebar_machine::settingKey(machine_, kPinnedName));
    else
        QSettings().setValue(sidebar_machine::settingKey(machine_, kPinnedName), paths_);
}

} // namespace faifocode
