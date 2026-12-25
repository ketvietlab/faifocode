#pragma once

// Git off the event loop, for the broker's turn reviews (ADR 0067) and its branch check
// around a Codex review turn (faifocode#295).
#include "core/GitInspection.h"

#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

class QObject;

namespace faifocode::daemon {

// Runs git in `directory`; `done` receives stdout, or nothing when git failed or ran past its
// timeout. With `indexFile`, git uses that index instead of the worktree's own. Git never
// prompts for credentials, and runs no hook, file monitor or diff program the repository's
// configuration names, nor its filters unless `filters` says why (core/GitInspection.h).
void runGit(QObject* owner, const QString& directory, const QStringList& arguments,
            std::function<void(std::optional<QString>)> done, const QString& indexFile = {},
            git_inspection::Filters filters = git_inspection::Filters::Blocked);

} // namespace faifocode::daemon
