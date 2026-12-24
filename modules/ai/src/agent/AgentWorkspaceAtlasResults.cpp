#include "agent/AgentWorkspaceView.h"
#include "agent/TranscriptAtlasLinks.h"
#include "agent/TranscriptNetworkPolicy.h"
#include "core/PathLinks.h"

#include <QDir>
#include <QFileInfo>

namespace faifocode {
QVariantMap AgentWorkspaceView::inspectAtlasResult(const QString& link) const {
    const auto unavailable = [](const QString& reason) {
        return QVariantMap{{"available", false}, {"error", reason}};
    };
    // A Relay transcript names no worktree to read from.
    if (transcriptOnly())
        return unavailable(tr("Atlas unavailable in this worktree."));
    const auto local = localLinkPath(link);
    // A path on another machine is opened only when the conversation works on that share.
    const bool onMachine = onOtherMachine();
    if (!local || !transcriptMayOpen(*local, onMachine ? QString{} : executionPath()))
        return unavailable(tr("This is not a local Atlas manifest."));
    const QString path = *local;
    if (!path.endsWith(".ketatlas/atlas.json"))
        return unavailable(tr("This is not an Atlas manifest."));
    if (executionContextSwitched_ && QDir::isRelativePath(path))
        return unavailable(tr("Worktree source unavailable. Open this Atlas from the Atlas list."));
    QString root;
    QString absolute;
    if (onMachine) {
        // The daemon resolves the path there; here it is only cleaned (ADR 0144).
        if (executionPath().isEmpty() || (!path.startsWith(u'/') && !executionCheckoutKnown()))
            return unavailable(tr("Atlas unavailable in this worktree."));
        root = QDir::cleanPath(executionPath());
        absolute = QDir::cleanPath(path.startsWith(u'/') ? path : root + u'/' + path);
    } else {
        root = QFileInfo(executionPath()).canonicalFilePath();
        absolute = QFileInfo(QDir(root).absoluteFilePath(path)).canonicalFilePath();
    }
    if (root.isEmpty() || absolute.isEmpty() || !absolute.startsWith(root + QLatin1Char('/')) ||
        (!onMachine && !path_links::resolvesInside(absolute, root)))
        return unavailable(tr("Atlas unavailable in this worktree."));
    if (!atlasResultInspector_)
        return unavailable(tr("Atlas actions are unavailable in this view."));
    auto result = atlasResultInspector_(absolute, root);
    result.insert("path", absolute);
    result.insert("root", root);
    return result;
}

void AgentWorkspaceView::openAtlasResult(const QString& link, const bool inBrowser) {
    // Re-resolve at click time: a manifest may have disappeared or become a symlink.
    const auto result = inspectAtlasResult(link);
    if (!result.value("available").toBool()) {
        emit composerErrorOccurred(result.value("error").toString());
        return;
    }
    emit atlasResultOpenRequested(result.value("path").toString(), result.value("root").toString(),
                                  inBrowser);
}
} // namespace faifocode
