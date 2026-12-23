#pragma once

#include "terminal/TerminalCommandBlock.h"

#include <QString>
#include <QVariantMap>

// Terminal text that waits in a composer as an attachment (#606). It is output of programs, so
// every line of it is quoted, and the lines around it are the only ones FaifoCode wrote.
namespace faifocode::terminal_attachment {

// The quoted output of one attachment, in UTF-8: a quarter of what one message may hold. The end
// gets the larger part, because that is where a failed build says why.
inline constexpr qsizetype maximumStartBytes = 16 * 1024;
inline constexpr qsizetype maximumEndBytes = 48 * 1024;
inline constexpr qsizetype maximumOutputBytes = maximumStartBytes + maximumEndBytes;
// Attachments a draft keeps (AgentWorkspaceView::saveAttachmentDraft).
inline constexpr qsizetype maximumAttachments = 16;

struct Content final {
    QString text;   // Exactly what the agent reads
    QString title;  // The command, for the card. Never saved: it may hold a password.
    QString detail; // "Failed with exit code 2 · middle left out"
};

[[nodiscard]] Content fromBlock(const TerminalCommandBlock& block);
[[nodiscard]] Content fromSelection(const TerminalSelection& selection);

// Writes the text to a file only this user can read, and returns the composer's attachment for it;
// empty when it could not be written.
[[nodiscard]] QVariantMap save(const Content& content);
[[nodiscard]] bool isTerminalText(const QVariant& attachment);
// The attachment without what must not reach the settings file.
[[nodiscard]] QVariant forDraft(const QVariant& attachment);
// These touch only files save() wrote.
[[nodiscard]] QString read(const QString& path);
void remove(const QString& path);
// Removes the files no saved draft names, which a crash or a quit left behind. Only before this
// process has a draft of its own.
void removeOrphans();

} // namespace faifocode::terminal_attachment
