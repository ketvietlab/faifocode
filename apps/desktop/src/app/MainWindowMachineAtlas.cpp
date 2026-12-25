#include "app/MainWindow.h"

#include "DaemonClient.h"
#include "app/AtlasConversationPanel.h"
#include "app/MachineAtlasResults.h"
#include "app/MachineWatch.h"
#include "machine/MachineAtlasCopies.h"
#include "machine/MachineAtlasListing.h"
#include "workspace/AtlasIndex.h"

#include <QJsonObject>
#include <QPointer>
#include <QTimer>

namespace faifocode {
namespace {

// Of the 2,000 folders and 1,000 files a connection may watch, so that the Explorer and the open
// files keep their part.
constexpr int maximumAtlasDirectories = 500;
constexpr int maximumAtlasFiles = 400;

bool belongsToAtlas(const QString& path) {
    return path.endsWith(QStringLiteral(".ketatlas")) ||
           path.endsWith(QStringLiteral(".ketatlas/atlas.json"));
}

} // namespace

QString MainWindow::machineAtlasUnavailableReason() const {
    if (!machine_.isRemote())
        return {};
    if (!machine_.daemon || !machine_.daemon->isReady())
        return tr("%1 is not connected.").arg(machine_.name);
    if (!machine_.daemon->hasFeature(QStringLiteral("fs.bundles/1")))
        return tr("Update FaifoEngine on this machine.");
    return {};
}

// docs/decisions/2026-12-22-linux-machine-atlas.md: the bundles stay on the machine, and the
// window shows copies of those that are open.
void MainWindow::setupMachineAtlas() {
    const auto find = [this](const QJsonObject& request, const QString& root,
                             const AtlasIndex::Found& found) {
        if (const auto reason = machineAtlasUnavailableReason(); !reason.isEmpty()) {
            found({}, reason, false);
            return;
        }
        machine_.daemon->call(QStringLiteral("fs.find_bundles"), request, {}, -1,
                              [root, found, id = machine_.id, name = machine_.name](
                                  const QJsonObject& reply, const QString& error) {
                                  if (error.isEmpty())
                                      found(machine_atlas::bundles(reply, root, id, name), {},
                                            reply.value("truncated").toBool());
                                  else
                                      found({}, error, false);
                              });
    };
    atlasIndex_->setMachine(machine_.name,
                            [find](const QString& root, const AtlasIndex::Found& found) {
                                find({{"path", root}}, root, found);
                            });
    machineAtlasResults_ = new MachineAtlasResults(
        [find](const QString& manifest, const QString& root,
               const MachineAtlasResults::Answer& answer) {
            find({{"path", root}, {"manifest", manifest}}, root,
                 [answer](const QVector<AtlasDescriptor>& found, const QString& error, bool) {
                     answer(found.value(0),
                            error.isEmpty() && found.isEmpty()
                                ? tr("Atlas manifest is missing, invalid or too large.")
                                : error);
                 });
        },
        this);

    auto* copies = MachineAtlasCopies::instance();
    const QPointer<remote::DaemonClient> daemon(machine_.daemon);
    copies->setRoute(machine_.id, [daemon](const QString& type, const QJsonObject& payload,
                                           const MachineAtlasCopy::Reply& reply) {
        if (daemon && daemon->isReady())
            daemon->call(type, payload, {}, -1, reply);
        else
            reply({}, tr("The machine is not connected."));
    });
    copies->setConnected(machine_.id, daemon && daemon->isReady());
    if (!daemon)
        return;
    // A browser viewer outlives the window, so its copy follows the connection by itself.
    disconnect(daemon, nullptr, copies, nullptr);
    connect(daemon, &remote::DaemonClient::readyChanged, copies,
            [copies, id = machine_.id](const bool ready) { copies->setConnected(id, ready); });
    connect(daemon, &QObject::destroyed, copies,
            [copies, id = machine_.id] { copies->setConnected(id, false); });
    connect(daemon, &remote::DaemonClient::readyChanged, atlasIndex_,
            [this] { atlasIndex_->scheduleRefresh(0); });
}

void MainWindow::followMachineAtlases() {
    auto* copies = MachineAtlasCopies::instance();
    const QString id = machine_.id;
    const auto noteChanged = [this, copies, id](const QString& path) {
        copies->noteChanged(id, path);
        if (!belongsToAtlas(path))
            return;
        atlasIndex_->scheduleRefresh();
        machineAtlasResults_->invalidate();
    };
    connect(machineWatch_, &MachineWatch::directoryChanged, this, noteChanged);
    connect(machineWatch_, &MachineWatch::fileChanged, this, noteChanged);
    connect(machineWatch_, &MachineWatch::gitChanged, this, [this, copies, id] {
        copies->noteGitChanged(id, fileContextRoot_.isEmpty() ? workspaceRoot_ : fileContextRoot_);
        machineAtlasResults_->invalidate();
        // Quick Open and the Atlas views ask again when they open.
        if (atlasWorkspaceMode_ ||
            (conversationAtlasPanel_ && conversationAtlasPanel_->isVisible()))
            atlasIndex_->scheduleRefresh();
    });
    connect(machineWatch_, &MachineWatch::everythingChanged, this, [this, copies, id] {
        copies->noteEverythingChanged(id);
        machineAtlasResults_->invalidate();
        atlasIndex_->scheduleRefresh();
    });
    connect(machineWatch_, &MachineWatch::unavailable, this, [this] {
        machineWatchLimited_ = true;
        machineWatchTimer_->start();
    });
    connect(copies, &MachineAtlasCopies::watchChanged, this, [this, id](const QString& machineId) {
        if (machineId == id)
            machineWatchTimer_->start();
    });
    if (machine_.daemon)
        connect(machine_.daemon.data(), &remote::DaemonClient::readyChanged, this, [this] {
            machineWatchLimited_ = false;
            machineWatchTimer_->start();
        });
}

void MainWindow::watchMachineAtlases() {
    const bool following = MachineWatch::supportedBy(machine_.daemon) && !machineWatchLimited_;
    const auto set = MachineAtlasCopies::instance()->watchSet(
        machine_.id, fileContextRoot_.isEmpty() ? workspaceRoot_ : fileContextRoot_, following,
        maximumAtlasDirectories, maximumAtlasFiles);
    machineWatch_->setAtlases(set.directories, set.files);
}

} // namespace faifocode
