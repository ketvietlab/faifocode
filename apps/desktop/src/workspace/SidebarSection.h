// A machine as the sidebar heads it (specs/003). Its repositories are given apart, by id.
#pragma once

#include <QDateTime>
#include <QString>

namespace faifocode {

struct SidebarSection final {
    enum class Route { None, Ssh, Relay };
    // Connecting is shown as reconnecting, with its own word. Elsewhere: open in another window.
    enum class State { Connected, Connecting, Reconnecting, Offline, Update, Elsewhere };

    QString id;
    QString name;
    Route route{Route::None};
    State state{State::Connected};
    // Why it is not connected, in words; the heading's tooltip says it.
    QString reason;
    // Since when it is offline.
    QDateTime since;
    bool canAddRepository{true};

    friend bool operator==(const SidebarSection&, const SidebarSection&) = default;
};

} // namespace faifocode
