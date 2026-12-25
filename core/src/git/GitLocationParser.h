#pragma once

#include "git/GitLocation.h"

#include <QByteArray>
#include <QString>

#include <optional>

namespace faifocode::git_parser {

// What identifies a checkout: its folder and its own Git directory, with the names a label shows.
struct Checkout final {
    QString root;
    QString gitDirectory;
    QString repository;
    QString worktree; // Empty for the main checkout.
    QString prefix;   // From the checkout's folder to the one asked about: "src/", or nothing.
};

// Reads `git rev-parse --show-toplevel --absolute-git-dir --git-common-dir --show-prefix`. A path
// with a line break in it cannot be told apart and gives nothing.
[[nodiscard]] std::optional<Checkout> parseCheckout(const QByteArray& output);

// The checkout's folder as `path`, a folder in it, spells it. Git's own answer has symbolic links
// resolved. Gives nothing when a link leads into the middle of the checkout. Compares text only.
[[nodiscard]] QString rootWithin(const QString& path, const QString& prefix);

} // namespace faifocode::git_parser
