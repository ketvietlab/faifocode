#pragma once

#include "VisibleText.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace faifocode::daemon {

// What a person is asked before a command runs, in two copies of the same question.
//
// `local` says exactly what will run: the whole command, its directory and the environment it
// changes. It exists only in memory and is returned only to local clients (this machine and SSH).
// `outgoing` is what the journal, the relay and phones get. It leaves out values that may be
// secret, and a long command is cut; its `reason` says so.
//
// In both, characters nobody would see are written as \u{...} (VisibleText.h), and
// `command_complete` says whether `command` is all of it.
struct ApprovalQuestion final {
    QJsonObject local;
    QJsonObject outgoing;
};

// A local question takes no more than this, so a page of pending questions always holds it.
inline constexpr qsizetype maximumApprovalQuestionBytes = 192 * 1024;

// What a provider will do takes no more than this; the rest is room for everything around it.
inline constexpr qsizetype maximumProviderTextBytes = maximumApprovalQuestionBytes - 48 * 1024;

// A worktree setup's record keeps this much of its commands; at this length it may be cut.
inline constexpr qsizetype maximumRecordedSetupCommands = 4096;

// A managed job at the Ask permission. `setup` is a worktree setup whose worktree changed before
// its approved commands could start.
[[nodiscard]] ApprovalQuestion managedTaskQuestion(const QJsonObject& task,
                                                   const QJsonObject& execution, bool setup);

// Whether a job's command can be shown in full; one that cannot is refused instead of asked about.
[[nodiscard]] bool fitsApprovalQuestion(const QString& title, const QJsonObject& execution);

// What the daemon adds to a provider's question, for each copy. Every value in it is visible text.
// A copy is not complete when a note says that something is unknown or not shown.
struct QuestionNotes final {
    QStringList local;
    QStringList outgoing;
    bool localComplete{true};
    bool outgoingComplete{true};
    bool moreLocally{false}; // the local copy shows more than the outgoing one
    bool hidden{false};      // the outgoing notes leave out values that may be secret

    void add(const QString& sentence) {
        local.append(sentence);
        outgoing.append(sentence);
    }
    // Neither copy can say it, because the provider did not.
    void addUnknown(const QString& sentence) {
        add(sentence);
        localComplete = false;
        outgoingComplete = false;
    }
};

// One line of provider text, all of it visible, with an ellipsis when it takes more than `bytes`.
[[nodiscard]] QString shortVisibleLine(const QString& text, qsizetype bytes);

// The outgoing copy has room for this many characters of what will run.
inline constexpr qsizetype outgoingCommandCharacters = 4096;

// A command a provider waits to run, with its own `details`, in `cwd` when that is known.
[[nodiscard]] ApprovalQuestion providerQuestion(const QJsonObject& details, const QString& command,
                                                const QuestionNotes& notes = {},
                                                const QString& cwd = {});

// Something else a provider waits to do, already written as visible text for each copy.
// `outgoing` holds nothing that may be secret.
[[nodiscard]] ApprovalQuestion visibleTextQuestion(const QJsonObject& details,
                                                   const VisiblePrefix& local,
                                                   const QString& outgoing,
                                                   const QuestionNotes& notes);

// A provider's tool call: what it will run or touch, then all of its input.
[[nodiscard]] ApprovalQuestion toolCallQuestion(const QString& tool, const QJsonObject& input,
                                                const QJsonObject& details);

// The same with only the input, whatever its type, and no summary before it.
[[nodiscard]] ApprovalQuestion toolInputQuestion(const QString& tool, const QJsonValue& input,
                                                 const QJsonObject& details);

} // namespace faifocode::daemon
