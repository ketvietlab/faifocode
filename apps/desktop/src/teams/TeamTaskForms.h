#pragma once

#include <QCoreApplication>
#include <QJsonObject>
#include <QString>

class QWidget;

namespace faifo {
class Dialog;
} // namespace faifo

namespace faifocode {

class TeamDirectory;

// The user's own controls over a team's tasks, each a dialog of its own over the task dialog or
// the team page. The user owns the team, so the daemon lets them do what the leader does and
// more (2026-12-08-owner-controls-team-tasks.md):
// - Edit: the title, the description, the dependencies and the acceptance criteria, whose text
//   the user rewrites, adds or removes and whose marks the user sets.
// - Change state: close the task (Done, with a note), send it back to To do, or block it with
//   a question.
// - Close findings: every open review finding, of any severity, accepted or handed over to
//   another task with a criterion for it, with a note.
// - Remove a step: one step of a task with several, with its criteria, from the task dialog.
// - New task: from the team page.
// Each sends one command under its key (TeamCommands), shows a refusal beside its buttons and
// closes when the daemon accepts.
class TeamTaskForms final {
    Q_DECLARE_TR_FUNCTIONS(faifocode::TeamTaskForms)

  public:
    static faifo::Dialog* openEdit(QWidget* anchor, TeamDirectory* teams, const QString& teamId,
                                   const QString& taskId);
    static faifo::Dialog* openCreate(QWidget* anchor, TeamDirectory* teams, const QString& teamId);
    static faifo::Dialog* openState(QWidget* anchor, TeamDirectory* teams, const QString& teamId,
                                    const QString& taskId);
    static faifo::Dialog* openFindings(QWidget* anchor, TeamDirectory* teams, const QString& teamId,
                                       const QString& taskId);
    // `step` is the step's index in the task, from 0.
    static faifo::Dialog* openStepRemoval(QWidget* anchor, TeamDirectory* teams,
                                          const QString& teamId, const QString& taskId, int step);

    // The open findings of a task's review record (`review_findings`), as the dialog lists them.
    [[nodiscard]] static QList<QJsonObject> openFindingsOf(const QJsonObject& task);
    // Which state changes the user may make from `state`: done, todo, blocked.
    [[nodiscard]] static QStringList stateChanges(const QString& state);
};

} // namespace faifocode
