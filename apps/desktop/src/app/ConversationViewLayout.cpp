#include "app/ConversationViewLayout.h"

#include <QtMath>

#include <algorithm>

namespace ketplus::conversation_view {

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

Geometry layout(const View view, const int workspaceWidth, const int windowWidth,
                const double zoom) {
    const int width = std::max(0, workspaceWidth);
    if (view == View::Chat)
        return {.listWidth = 0, .contentWidth = 0, .chatWidth = width};
    const auto px = [zoom](const double points) { return points * zoom; };
    // Below the breakpoint the explorer and the change list give up 15%; from it the
    // conversation beside them takes 20% more (the mock's WorkspaceScreen.preferredChat).
    const bool wide = windowWidth >= wideWindow;
    const int list = qRound(px(wide ? 248 : 211));
    const int preferredChat =
        qRound((wide ? 1.2 : 1.0) * std::max(px(320), std::min(px(400), width * 0.33)));
    const int minimumContent = qRound(px(280));
    // Git's change list cannot fold away; the explorer leaves first when the window narrows.
    const bool listShown = view == View::Git || width - list - preferredChat - 1 >= minimumContent;
    const int side = listShown ? list : 0;
    const int chat =
        std::max(qRound(px(240)), std::min(preferredChat, width - side - minimumContent - 1));
    const int handles = (listShown ? 1 : 0) + 1;
    return {.listWidth = side,
            .contentWidth = std::max(0, width - side - chat - handles),
            .chatWidth = chat};
}

} // namespace ketplus::conversation_view
