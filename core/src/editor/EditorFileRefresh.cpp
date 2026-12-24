#include "editor/EditorWidget.h"

#include <QPointer>
#include <ScintillaMessages.h>

namespace faifocode {
namespace {
constexpr unsigned int message(Scintilla::Message value) {
    return static_cast<unsigned int>(value);
}
} // namespace

Document::Result EditorWidget::refreshFromDisk() {
    if (document_->isUntitled() || document_->isModified())
        return {true, {}};
    if (hibernated_)
        return restoreFromDisk();
    return reloadFromDisk();
}

Document::Result EditorWidget::reloadFromDisk() {
    if (document_->isUntitled() || hibernated_)
        return restoreFromDisk();

    // Read before changing the live document. Size/mtime alone miss quick equal-size edits.
    // A copy keeps a user-chosen encoding; otherwise it is detected again.
    Document latest = *document_;
    // Reading a machine's file runs an event loop, in which this tab may close.
    const QPointer<EditorWidget> self(this);
    const auto loaded = latest.reload(latest.filePath());
    if (!self)
        return {true, {}};
    if (!loaded.ok)
        return {false, loaded.error};
    if (loaded.content == text()) {
        // Preserve undo/redo and selections when nothing changed.
        *document_ = std::move(latest);
        markSaved();
        return {true, {}};
    }

    const ViewState state{
        .caret = send(message(Scintilla::Message::GetCurrentPos)),
        .anchor = send(message(Scintilla::Message::GetAnchor)),
        .firstVisibleLine = send(message(Scintilla::Message::GetFirstVisibleLine)),
        .horizontalOffset = send(message(Scintilla::Message::GetXOffset)),
    };
    *document_ = std::move(latest); // Keep the shared Document identity for split views.
    setText(loaded.content);
    configureLexerForPath(document_->filePath());
    restoreViewState(state);
    updateMarkdownPresentation();
    return {true, {}};
}
} // namespace faifocode
