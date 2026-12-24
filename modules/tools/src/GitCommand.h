#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace faifocode::git {

struct GitAnswer {
    QByteArray output;
    QString error; // In words; empty when git ended well.
    QByteArray stderrOutput{};
    int exitCode = -1;
};

// Runs the system git in `directory` without the caller's GIT_* variables, prompts, optional
// locks or file system monitor. Blocks: run it off the UI or daemon event loop.
[[nodiscard]] GitAnswer runGit(const QString& directory, const QStringList& arguments,
                               int timeoutMs = 15000, bool cLocale = false);

} // namespace faifocode::git
