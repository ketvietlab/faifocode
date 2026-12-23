#pragma once

#include "terminal/TerminalTitle.h"
#include "terminal_app/panes/TerminalPaneTree.h"

#include <QJsonObject>
#include <QList>
#include <QMargins>
#include <QRect>
#include <QString>

#include <functional>
#include <optional>

namespace faifocode {

// A screen as a saved window remembers it, and as windows are placed on it now.
struct TerminalScreen final {
    QString name;
    QRect available; // Without the menu bar and the Dock.

    bool operator==(const TerminalScreen&) const = default;
};

struct TerminalTabLayout final {
    TerminalPaneTree panes;
    TerminalTitleSettings title;
};

// What it takes to open a FaifoTerm window again, without what its terminals showed.
struct TerminalWindowLayout final {
    enum class State { Normal, Maximized, FullScreen };

    QRect geometry; // Without the frame, and as it was before the window filled the screen.
    TerminalScreen screen;
    State state{State::Normal};
    QString customTitle;
    int currentTab{0};
    QList<TerminalTabLayout> tabs;
};

// The open windows as window groups (#612) save them, and Resume (#613) after them. The format is
// described in docs/decisions/2026-12-23-terminal-window-layout-format.md.
struct TerminalArrangement final {
    static constexpr int maximumWindows = 32;
    static constexpr int maximumTabs = 64;   // Of one window.
    static constexpr int maximumPanes = 256; // Of all windows; each one is a shell to start.
    static constexpr int maximumPathLength = 4096;

    QList<TerminalWindowLayout> windows;
    int front{0};

    [[nodiscard]] int tabCount() const;
    [[nodiscard]] int paneCount() const;
    [[nodiscard]] QString summary() const; // Such as "2 windows, 5 tabs".
    // False when fromJson() would leave something out.
    [[nodiscard]] bool fitsLimits() const;

    // Window by window, tab by tab and in reading order, as TerminalWindow::panes() lists them.
    void changePanes(const std::function<void(TerminalPaneSpec&)>& change);

    [[nodiscard]] QJsonObject toJson() const;
    // Reads what it can of a file that may be damaged or edited: values that make no sense are
    // repaired, and windows and tabs without content or over the limits are left out.
    [[nodiscard]] static TerminalArrangement fromJson(const QJsonObject& json);
};

// Where a saved window goes on the screens there are now, the primary one first: at its place on
// the screen with the same name, or else on the primary one, moved and shrunk until the window and
// its frame are inside the available area.
[[nodiscard]] QRect placeTerminalWindow(const TerminalWindowLayout& window,
                                        const QList<TerminalScreen>& screens,
                                        const QMargins& frame = {});

} // namespace faifocode
