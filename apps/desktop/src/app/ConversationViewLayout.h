#pragma once

#include <QString>

namespace faifocode::conversation_view {

// How a conversation lays out its content (the mock's Git | Editor | Chat switch). Chat keeps
// the transcript in the middle and content in the pane beside it; Editor puts the explorer and
// the content tabs in the middle, Git the worktree's changes and their diff, and both move the
// conversation to a column on the right.
enum class View { Chat, Editor, Git };

[[nodiscard]] QString name(View view);
// "chat" (or anything unknown), "editor" or "git".
[[nodiscard]] View fromName(const QString& name);

// The window width, in points, from which the conversation beside Editor and Git takes a
// larger share (40% of the workspace, 480 to 720 points) and the explorer or change list keeps
// its full width.
inline constexpr int wideWindow = 1600;

// Widths the user dragged the columns to, in points at 100% zoom; 0 keeps the default. One
// pair serves Editor and Git, so switching between them never moves the conversation.
struct DraggedWidths final {
    double list{0};
    double chat{0};
};

struct Geometry final {
    // The explorer (Editor) or the change list (Git); 0 when it is not shown.
    int listWidth{0};
    // The middle: the content tabs.
    int contentWidth{0};
    // The conversation's column on the right; the whole width in Chat.
    int chatWidth{0};
};

// The mock's WorkspaceScreen geometry for a workspace `workspaceWidth` wide in a window
// `windowWidth` points wide, at interface `zoom`. A `dragged` width replaces that column's
// default. The content keeps at least 280 points: a narrow window drops the explorer first,
// then narrows the conversation. Rules between the columns are the splitter's handles and are
// not counted.
[[nodiscard]] Geometry layout(View view, int workspaceWidth, int windowWidth, double zoom,
                              DraggedWidths dragged = {});

} // namespace faifocode::conversation_view
