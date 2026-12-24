#pragma once

#include <QJsonObject>
#include <QString>

namespace faifocode::daemon {

// What a person is asked before a command runs, in two copies of the same question.
//
// `local` says exactly what will run: the whole command, its directory and the environment it
// changes. It exists only in memory and is returned only to local clients (this machine and SSH).
// `outgoing` is what the journal, the relay and phones get. A background task's leaves out values
// that may be secret; a long command is cut; its `reason` says so.
//
// In both, characters nobody would see are written as \u{...} (VisibleText.h), and
// `command_complete` says whether `command` is all of it.
struct ApprovalQuestion final {
    QJsonObject local;
    QJsonObject outgoing;
};

// A local question takes no more than this, so a page of pending questions always holds it.
inline constexpr qsizetype maximumApprovalQuestionBytes = 192 * 1024;

// A worktree setup's record keeps this much of its commands; at this length it may be cut.
inline constexpr qsizetype maximumRecordedSetupCommands = 4096;

// A managed job at the Ask permission. `setup` is a worktree setup whose worktree changed before
// its approved commands could start.
[[nodiscard]] ApprovalQuestion managedTaskQuestion(const QJsonObject& task,
                                                   const QJsonObject& execution, bool setup);

// Whether a job's command can be shown in full; one that cannot is refused instead of asked about.
[[nodiscard]] bool fitsApprovalQuestion(const QString& title, const QJsonObject& execution);

// A command a provider waits to run, from its own `details`, in `cwd` when that is known.
[[nodiscard]] ApprovalQuestion providerQuestion(QJsonObject details, const QString& cwd = {});

// A provider's tool call: what it will run or touch, then all of its input.
[[nodiscard]] ApprovalQuestion toolCallQuestion(const QString& tool, const QJsonObject& input,
                                                QJsonObject details);

} // namespace faifocode::daemon
