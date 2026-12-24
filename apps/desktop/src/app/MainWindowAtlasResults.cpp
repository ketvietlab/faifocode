#include "agent/AgentWorkspaceView.h"
#include "app/MachineAtlasResults.h"
#include "app/MainWindow.h"
#include "atlas/ManagedAtlasViewers.h"
#include "workspace/AtlasIndex.h"

#include <QStatusBar>

namespace faifocode {
void MainWindow::connectAtlasResults(AgentWorkspaceView* chat) {
    // Atlas reads manifests from This Mac's disk; without an inspector the chat offers no action.
    if (machine_.isRemote())
        return;
    connect(ManagedAtlasViewers::instance(), &ManagedAtlasViewers::changed, chat,
            &AgentWorkspaceView::atlasResultsChanged);
    if (machineAtlasResults_)
        connect(machineAtlasResults_, &MachineAtlasResults::changed, chat,
                &AgentWorkspaceView::atlasResultsChanged);
    // A machine's manifest is read there, never at the same path on this computer.
    const auto read = [this](const QString& path, const QString& root) {
        if (!machine_.isRemote()) {
            const auto atlas = AtlasIndex::readManifest(path, root);
            return MachineAtlasResults::Result{
                atlas, atlas.path.isEmpty() ? tr("Atlas manifest is missing, invalid or too large.")
                                            : QString{}};
        }
        auto result = machineAtlasResults_->result(path, root);
        if (result.atlas.path.isEmpty() && result.error.isEmpty())
            result.error = tr("Reading the Atlas on %1...").arg(machine_.name);
        return result;
    };
    chat->setAtlasResultInspector([read](const QString& path, const QString& root) {
        const auto [atlas, error] = read(path, root);
        if (atlas.path.isEmpty())
            return QVariantMap{{"available", false}, {"error", error}};
        return QVariantMap{
            {"available", true},
            {"title", atlas.title},
            {"screens", atlas.screenCount},
            {"flows", atlas.flowCount},
            {"relativePath", atlas.relativePath},
            {"viewerError", ManagedAtlasViewers::instance()->errorFor(atlas.atlasId())}};
    });
    connect(chat, &AgentWorkspaceView::atlasResultOpenRequested, this,
            [this, chat, read](const QString& path, const QString& root, bool inBrowser) {
                // Reject stale actions after navigation. Never move a result into another repo.
                if (gitPathForWindow(chat->executionPath()) != root ||
                    gitPathForWindow(workspaceRoot_) != root) {
                    statusBar()->showMessage(tr("Open the Atlas in its original worktree."));
                    return;
                }
                const auto atlas = read(path, root).atlas;
                if (atlas.path.isEmpty()) {
                    statusBar()->showMessage(tr("Atlas manifest is no longer available."));
                    return;
                }
                if (inBrowser)
                    ManagedAtlasViewers::instance()->open(atlas, this);
                else
                    editAtlasInFaifoCode(atlas);
            });
}
} // namespace faifocode
