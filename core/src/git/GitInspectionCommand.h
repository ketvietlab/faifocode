#pragma once

#include "git/GitCommand.h"

namespace faifocode {

// gitProcessEnvironment for a command FaifoCode runs on its own: it downloads nothing.
[[nodiscard]] QProcessEnvironment gitInspectionEnvironment();

// What to tell the user when an inspecting command failed. Git's own words, unless it lacks an
// object it may not download.
[[nodiscard]] QByteArray gitInspectionError(const QByteArray& error);

// startGitCommand for a command that only looks at the repository (core/GitInspection.h): asks
// for the repository's filters first when they matter, then runs `arguments` without any program
// the repository's configuration names. The timeout holds for each of the two.
void startGitInspection(QObject* owner, const QString& executable, const QStringList& arguments,
                        const QString& workingDirectory, int timeoutMilliseconds,
                        GitCommandCallback callback);

} // namespace faifocode
