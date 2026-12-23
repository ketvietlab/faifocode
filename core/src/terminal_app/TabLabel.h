#pragma once

#include "git/GitLocation.h"

#include <QString>
#include <QStringList>

#include <functional>

namespace faifocode {

// What a tab knows about itself. Its place in Git names it, unless there is none, the user chose
// the title or the shell ended: then the title does.
struct TabFacts final {
    QString title;           // TerminalTab::title(), cleaned already.
    bool titleChosen{false}; // The user named the tab or picked what its title shows.
    bool ended{false};       // The title then says how, for example "Exited (1)".
    QString directory;       // Empty when it is not known, for example in an ssh session.
    GitLocation location;
};

struct TabLabel final {
    QString title;          // For a window title: not shortened to fit a tab.
    QString text;           // For a tab: the title, shortened to fit, with '&' escaped.
    QString toolTip;        // Rich text, with everything in it escaped.
    QString accessibleName; // Says in words what the dot shows.
    bool dirty{false};      // Show the dot.

    friend bool operator==(const TabLabel&, const TabLabel&) = default;
};

// `fits` says whether a tab has room for a text. Names give way evenly before anything is lost.
[[nodiscard]] TabLabel tabLabel(const TabFacts& facts,
                                const std::function<bool(const QString&)>& fits = {});

// "feature/login (harbor-login)": how a checkout is named inside its repository. The main
// checkout has no worktree name.
[[nodiscard]] QString checkoutName(const QString& branch, const QString& head,
                                   const QString& worktree);

// Tabs and menus take '&' for the mark of a shortcut.
[[nodiscard]] QString menuEscaped(QString text);

// A tooltip that shows these lines as they are, whatever a folder is called. Characters that hide
// text or change its direction are left out.
[[nodiscard]] QString literalToolTip(QStringList lines);

} // namespace faifocode
