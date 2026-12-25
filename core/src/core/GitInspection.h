#pragma once

// The one rule for Git commands FaifoCode runs on its own to look at a repository: opening it,
// refreshing its state, showing a change. They run no program the repository's configuration
// names. Commands the user asks for (stage, commit, push, checkout) do not come through here and
// keep the repository's hooks and filters. docs/git.md says what a user sees of this.
#include <QByteArray>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <optional>

namespace faifocode::git_inspection {

// Whether the repository's own filter drivers (filter.<name>.clean and the like) may run. Each
// exception belongs to one caller's purpose; everything else about the command stays blocked.
enum class Filters {
    // The default. File contents are compared as they are on disk, and a submodule counts by its
    // commit only, because looking inside one runs its filters.
    Blocked,
    // Is a worktree FaifoCode works in clean? Without its filters a fresh checkout reads as
    // changed, which would hold up the task, its setup or its removal.
    KeptForCleanCheck,
    // The tree of a worktree's files written for a reviewer the user assigned. Without the
    // filters `git add` would store the unfiltered contents, also of files nobody changed.
    KeptForReviewSnapshot,
};

// The global options every inspecting command starts with.
[[nodiscard]] QStringList options();

// `arguments` (a command, after its global options if any) with the flags that keep it from
// running diff programs and, with Filters::Blocked, from looking inside submodules. A flag of the
// caller's own wins: `--ignore-submodules=none` is only for a comparison of two commits, or
// together with a Filters exception.
[[nodiscard]] QStringList withoutPrograms(const QStringList& arguments,
                                          Filters filters = Filters::Blocked);

// Whether the command reads working files through filters, so that filterOverrides must be asked
// for first.
[[nodiscard]] bool needsFilterOverrides(const QStringList& arguments,
                                        Filters filters = Filters::Blocked);
// Lists the filter settings that hold where `arguments` would run. It runs nothing. Git before
// 2.26 does not know scopes and exits with usageError: ask again with `scoped` false.
constexpr int usageError = 129;
[[nodiscard]] QStringList filterQuery(const QStringList& arguments, bool scoped = true);
// The options that blank every filter driver the repository's own configuration defines or
// changes. The user's drivers, such as Git LFS from the global configuration, stay, unless the
// repository extends Git LFS with programs of its own or the answer has no scopes. Nothing when
// the drivers are unknown or one cannot be overridden: then the command must not run.
[[nodiscard]] std::optional<QStringList> filterOverrides(int exitCode, const QByteArray& output,
                                                         bool scoped = true);

// The whole command line, once the overrides are known (empty when none are needed).
[[nodiscard]] QStringList command(const QStringList& arguments, const QStringList& filterOverrides,
                                  Filters filters = Filters::Blocked);

// `command` for a caller that may block: asks for the filters itself when they matter. An empty
// directory keeps this process's own. Nothing when the command must not run.
[[nodiscard]] std::optional<QStringList> prepare(const QString& program, const QString& directory,
                                                 const QProcessEnvironment& environment,
                                                 const QStringList& arguments,
                                                 Filters filters = Filters::Blocked,
                                                 int timeoutMilliseconds = 5000);

// Keeps a partial clone from downloading objects it lacks: the address and the program that
// fetches them come from its configuration.
void blockDownloads(QProcessEnvironment& environment);
// Whether Git failed because an object is not in the repository on this computer.
[[nodiscard]] bool lacksObject(const QByteArray& error);

} // namespace faifocode::git_inspection
