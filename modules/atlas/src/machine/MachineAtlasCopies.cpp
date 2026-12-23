#include "machine/MachineAtlasCopies.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QPointer>

#include <algorithm>
#include <utility>

namespace faifocode {
namespace {

bool inside(const QString& path, const QString& folder) {
    return !folder.isEmpty() &&
           (path == folder || path.startsWith(folder.endsWith(u'/') ? folder : folder + u'/'));
}

} // namespace

MachineAtlasCopies::MachineAtlasCopies(QObject* parent) : QObject(parent) {
    MachineAtlasFolder::removeLeftovers();
}

MachineAtlasCopies* MachineAtlasCopies::instance() {
    static auto* copies = new MachineAtlasCopies(QCoreApplication::instance());
    return copies;
}

void MachineAtlasCopies::setRoute(const QString& machineId, MachineAtlasCopy::Call call) {
    machines_[machineId].call = std::move(call);
}

void MachineAtlasCopies::setConnected(const QString& machineId, const bool connected) {
    machines_[machineId].connected = connected;
    for (const auto& copy : of(machineId))
        copy->setConnected(connected);
}

bool MachineAtlasCopies::isConnected(const QString& machineId) const {
    return machines_.value(machineId).connected;
}

QList<MachineAtlasCopies::CopyPointer> MachineAtlasCopies::of(const QString& machineId) const {
    QList<CopyPointer> found;
    for (const auto& entry : copies_)
        if (auto copy = entry.lock(); copy && copy->atlas().machineId == machineId)
            found.append(copy);
    // The hash has no order; the watch set must not change without a reason.
    std::sort(found.begin(), found.end(),
              [](const auto& first, const auto& second) { return first->id() < second->id(); });
    return found;
}

MachineAtlasCopies::CopyPointer MachineAtlasCopies::find(const QString& atlasId) const {
    return copies_.value(atlasId).lock();
}

MachineAtlasCopies::CopyPointer MachineAtlasCopies::open(const AtlasDescriptor& atlas) {
    if (auto copy = find(atlas.atlasId()))
        return copy;
    const QPointer<MachineAtlasCopies> self(this);
    const auto call = [self, machineId = atlas.machineId](const QString& type,
                                                          const QJsonObject& payload,
                                                          const MachineAtlasCopy::Reply& reply) {
        const auto route = self ? self->machines_.value(machineId).call : MachineAtlasCopy::Call{};
        if (route)
            route(type, payload, reply);
        else
            reply({}, tr("The machine is not connected."));
    };
    // Its last owner may be running code of the copy itself.
    CopyPointer copy(new MachineAtlasCopy(atlas, call), [self](MachineAtlasCopy* unused) {
        const auto id = unused->id();
        const auto machineId = unused->atlas().machineId;
        unused->disconnect();
        unused->deleteLater();
        if (!self)
            return;
        if (const auto entry = self->copies_.constFind(id);
            entry != self->copies_.cend() && entry->expired())
            self->copies_.erase(entry);
        self->partly_.remove(id);
        emit self->watchChanged(machineId);
    });
    copy->setConnected(isConnected(atlas.machineId));
    connect(copy.get(), &MachineAtlasCopy::filesListed, this,
            [this, machineId = atlas.machineId] { emit watchChanged(machineId); });
    copies_.insert(atlas.atlasId(), copy);
    emit watchChanged(atlas.machineId);
    return copy;
}

MachineAtlasCopies::WatchSet MachineAtlasCopies::watchSet(const QString& machineId,
                                                          const QString& checkout,
                                                          const bool following,
                                                          const int maximumDirectories,
                                                          const int maximumFiles) {
    WatchSet set;
    for (const auto& copy : of(machineId)) {
        const QString root = copy->atlas().directory;
        QSet<QString> directories{root};
        const auto addWithParents = [&directories, &root](QString folder) {
            for (; folder != QStringLiteral("."); folder = QFileInfo(folder).path())
                directories.insert(root + u'/' + folder);
        };
        QStringList files{copy->atlas().path};
        for (const auto& name : copy->files()) {
            const QString path = root + u'/' + name;
            if (path != copy->atlas().path)
                files.append(path);
            addWithParents(QFileInfo(name).path());
        }
        for (const auto& folder : copy->emptyFolders())
            addWithParents(folder);
        const bool fits = set.directories.size() + directories.size() <= maximumDirectories &&
                          set.files.size() + files.size() <= maximumFiles;
        if (fits) {
            set.directories += directories.values();
            set.files += files;
            partly_.remove(copy->id());
        } else {
            partly_.insert(copy->id());
        }
        copy->setFollowed(following && (fits || inside(root, checkout)));
    }
    set.directories.sort();
    set.files.sort();
    return set;
}

void MachineAtlasCopies::noteChanged(const QString& machineId, const QString& path) {
    for (const auto& copy : of(machineId))
        if (inside(path, copy->atlas().directory))
            copy->noteChanged();
}

void MachineAtlasCopies::noteGitChanged(const QString& machineId, const QString& checkout) {
    for (const auto& copy : of(machineId))
        if ((partly_.contains(copy->id()) || copy->status() == MachineAtlasCopy::Status::Gone) &&
            inside(copy->atlas().directory, checkout))
            copy->noteChanged();
}

void MachineAtlasCopies::noteEverythingChanged(const QString& machineId) {
    for (const auto& copy : of(machineId))
        copy->noteChanged();
}

} // namespace faifocode
