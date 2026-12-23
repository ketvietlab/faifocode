// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QList>
#include <QString>

// Where a tab is, as the tab strip shows it (#608). The mock's folders are made up, so a capture
// holds no real repository or path.
struct MockLocation {
    QString path;
    QString repository; // Empty outside a repository.
    QString branch;
    QString worktree; // The folder's name, for a linked worktree only.
    bool dirty = false;
    QString customTitle; // Set in the Inspector (#610); wins over everything else.
};

namespace mock_locations {

// One repository with two linked worktrees, a folder outside any repository and a renamed tab.
[[nodiscard]] QList<MockLocation> tabs();
// The checkouts New Tab in Worktree lists, the main one first.
[[nodiscard]] QList<MockLocation> worktrees();

// The branch, with the folder of a linked worktree.
[[nodiscard]] QString checkoutText(const MockLocation& location);
[[nodiscard]] QString tabText(const MockLocation& location);
[[nodiscard]] QString toolTip(const MockLocation& location);

} // namespace mock_locations
