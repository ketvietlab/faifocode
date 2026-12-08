#include "agent/AgentWorkspaceView.h"
#include "agent/TranscriptSyntax.h"

#include "FaifoAppearance.h"
#include <QQuickTextDocument>

namespace faifocode {
void AgentWorkspaceView::formatCommandDocument(QObject* document, const QString& command) {
    auto* quickDocument = qobject_cast<QQuickTextDocument*>(document);
    if (quickDocument == nullptr)
        return;
    applyShellCommandSyntax(quickDocument->textDocument(), command,
                            faifo::Appearance::instance().theme(), colorScheme_.get());
}
} // namespace faifocode
