#include "app/ConversationViewLayout.h"

#include <QtMath>

#include <algorithm>

namespace faifocode::conversation_view {

QString name(const View view) {
    switch (view) {
    case View::Editor:
        return QStringLiteral("editor");
    case View::Git:
        return QStringLiteral("git");
    case View::Chat:
        break;
    }
    return QStringLiteral("chat");
}

View fromName(const QString& name) {
    if (name == QLatin1String("editor"))
        return View::Editor;
    if (name == QLatin1String("git"))
        return View::Git;
    return View::Chat;
}

Geometry layout(const View view, const int workspaceWidth, const int windowWidth, const double zoom,
                const DraggedWidths dragged) {
    const int width = std::max(0, workspaceWidth);
    if (view == View::Chat)
        return {.listWidth = 0, .contentWidth = 0, .chatWidth = width};
    const auto px = [zoom](const double points) { return points * zoom; };
    // Below the breakpoint the explorer and the change list give up 15%; from it the
    // conversation beside them takes 32% of the workspace, so a large screen gives the
    // transcript room to read without crowding the editor.
    const bool wide = windowWidth >= wideWindow;
    const int list = qRound(dragged.list > 0 ? px(dragged.list) : px(wide ? 248 : 211));
    const int preferredChat = dragged.chat > 0 ? qRound(px(dragged.chat))
                              : wide ? qRound(std::clamp(width * 0.32, px(384), px(576)))
                                     : qRound(std::max(px(320), std::min(px(400), width * 0.33)));
    // Columns the user sized may leave the content as narrow as the splitter lets them drag
    // it, and narrow the conversation before the explorer leaves, so opening a file after a
    // drag lays the columns out as they were.
    const bool sized = dragged.list > 0 || dragged.chat > 0;
    const int minimumContent = qRound(px(sized ? 240 : 280));
    const int minimumChat = qRound(px(240));
    // Git's change list cannot fold away; the explorer leaves first when the window narrows.
    const bool listShown =
        view == View::Git ||
        width - list - (sized ? minimumChat : preferredChat) - 1 >= minimumContent;
    const int side = listShown ? list : 0;
    const int chat =
        std::max(minimumChat, std::min(preferredChat, width - side - minimumContent - 1));
    const int handles = (listShown ? 1 : 0) + 1;
    return {.listWidth = side,
            .contentWidth = std::max(0, width - side - chat - handles),
            .chatWidth = chat};
}

} // namespace faifocode::conversation_view
