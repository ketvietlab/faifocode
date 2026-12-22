#pragma once

#include "git/GitLocation.h"

#include <QString>

namespace faifocode {

// What a tab knows about itself. The label takes the first of these it has: the title the user
// gave it, how its shell ended, its place in Git, and the shell's own title, which falls back to
// the folder's name.
struct TabFacts final {
    QString customTitle;
    QString shellTitle;
    bool ended{false}; // shellTitle then says how, for example "Exited (1)".
    QString directory;
    GitLocation location;
};

struct TabLabel final {
    QString title;          // For a window title.
    QString text;           // For a tab: the title, with '&' escaped.
    QString toolTip;        // Rich text, with everything in it escaped.
    QString accessibleName; // Says in words what the dot shows.
    bool dirty{false};      // Show the dot.

    friend bool operator==(const TabLabel&, const TabLabel&) = default;
};

[[nodiscard]] TabLabel tabLabel(const TabFacts& facts);

// "feature/login (harbor-login)": how a checkout is named inside its repository. The main
// checkout has no worktree name.
[[nodiscard]] QString checkoutName(const QString& branch, const QString& head,
                                   const QString& worktree);

// Names come from folders, branches and programs: without the characters that hide text or change
// its direction, and with '&' escaped, since tabs and menus take it for a shortcut.
[[nodiscard]] QString plainName(const QString& name);
[[nodiscard]] QString menuEscaped(QString text);

} // namespace faifocode
