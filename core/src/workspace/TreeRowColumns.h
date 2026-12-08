#pragma once

#include "FaifoControlRecipes.h"
#include "FaifoSurfaceRecipes.h"
#include "ui/Theme.h"

#include <QColor>

namespace faifocode::tree_rows {

// Where a tree row puts its parts, in pixels from the row's left edge. `px` turns a kit length
// into device-independent pixels at the interface zoom. A file and a folder at one depth share
// the icon and the name columns: the file keeps the width of the folder's chevron free, so
// nothing about a row's kind moves what follows it. Depths indent as faifo::FileRow does: the
// open folder's own entries are depth 0 and start at the row's padding, under the folder's
// name, and each depth steps by the kit's indent step (a chevron and its gap), so a folder's
// entries start under its icon.
struct ExplorerColumns final {
    int chevron = 0;
    int icon = 0;
    int text = 0;
};

template <typename Scale>
[[nodiscard]] ExplorerColumns explorerColumns(const faifo::FileRowRecipe& recipe, const int depth,
                                              Scale&& px) {
    const int gap = px(recipe.folderSpacing);
    ExplorerColumns columns;
    columns.chevron =
        px(depth == 0 ? recipe.paddingInline : recipe.indentStart + depth * recipe.indentStep);
    columns.icon = columns.chevron + px(recipe.chevronSize) + gap;
    columns.text = columns.icon + px(recipe.iconSize) + gap;
    return columns;
}

// Indent guides: one faint line down the middle of each ancestor level's chevron, so the
// entries of a folder read as a column. A row at depth n draws the guides of levels 0 to n-1, and
// neighbouring rows join them into one line.
template <typename Scale>
[[nodiscard]] int indentGuide(const faifo::FileRowRecipe& recipe, const int level, Scale&& px) {
    return explorerColumns(recipe, level, px).chevron + px(recipe.chevronSize) / 2;
}

// The guides are the muted text colour, faint beside the rows' own text.
[[nodiscard]] inline QColor indentGuideColor(const faifo::Theme theme) {
    QColor color(themeTokenColor(QStringLiteral("text-muted"), theme == faifo::Theme::Dark));
    color.setAlphaF(0.18);
    return color;
}

// A Git changes group header: its chevron, then its title. The folders and files under a group
// take the Explorer's columns (explorerColumns), from depth 0.
struct SourceControlColumns final {
    int groupChevron = 0;
    int groupText = 0;
};

template <typename Scale>
[[nodiscard]] SourceControlColumns sourceControlColumns(const faifo::FileRowRecipe& file,
                                                        const faifo::GroupHeaderRecipe& group,
                                                        Scale&& px) {
    SourceControlColumns columns;
    columns.groupChevron = px(file.paddingInline);
    columns.groupText = columns.groupChevron + px(group.iconSize) + px(file.spacing);
    return columns;
}

} // namespace faifocode::tree_rows
