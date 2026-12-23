#pragma once

#include "app/ExecutionWorktreeDialog.h"
#include "runners/RunnersRequester.h"

class QWidget;

namespace faifocode {

// "Set up or test…": what a worktree's .faifocode/worktree.yaml would run, where, and the
// repository's one approval of that file, which can be withdrawn here. Opening it runs nothing;
// the daemon checks the stored approval again before the first command. `request` sends
// session.setup.* for the conversation that owns the worktree and `runners` sends runner.list.
// `taskId` names a setup job to try again: the dialog is then about that job's worktree, wherever
// the conversation works now. `started` is called once a job is accepted: the conversation's
// background tasks show its state, output and Stop.
void showWorktreeSetupDialog(QWidget* parent, ExecutionWorktreeRequest request,
                             runners::Requester runners, const QString& taskId = {},
                             std::function<void()> started = {});

} // namespace faifocode
