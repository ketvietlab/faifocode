#pragma once

#include "git/GitLocation.h"

#include <QByteArray>
#include <QStringList>

#include <optional>

namespace faifocode::git_parser {

// What identifies a checkout: its folder and its own Git directory, with the names a label shows.
struct Checkout final {
    QString root;
    QString gitDirectory;
    QString repository;
    QString worktree; // Empty for the main checkout.
};

// Reads `git rev-parse --show-toplevel --absolute-git-dir --git-common-dir`. A path with a line
// break in it cannot be told apart and gives nothing.
[[nodiscard]] std::optional<Checkout> parseCheckout(const QByteArray& output);

// Reads `git config -z --show-scope --name-only --get-regexp ^filter\.` and returns the -c
// arguments that blank every filter driver the repository's own config defines or changes. The
// user's drivers, such as Git LFS from the global config, stay. Gives nothing when a driver's name
// cannot be overridden from the command line.
[[nodiscard]] std::optional<QStringList> repositoryFilterOverrides(const QByteArray& output);

} // namespace faifocode::git_parser
