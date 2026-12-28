// ADR 2026-12-28 (team refresh): what a refresh closes, as the journal keeps it.
#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>

namespace faifocode::daemon {

// One closed round of a team.
struct TeamRoundRecord final {
    qint64 teamId{0};
    qint64 round{0};
    QString startedAt;
    QString closedAt;
    QString actor;
    qint64 teamRevision{0};
    // The newest Updates row of the round; team views show only what is above it.
    qint64 updatesThrough{0};
    int tasks{0};
    int decisions{0};
    bool historyDeleted{false};
};

// A task or a decision moved off the board, as its JSON was.
struct TeamRoundItem final {
    qint64 teamId{0};
    qint64 round{0};
    // "task" or "decision".
    QString kind;
    // The n of T-n and D-n.
    qint64 number{0};
    QString itemId;
    QJsonObject document;
    // An archived task that still has a local log or a shared folder: cleanup reads these only.
    bool placesLeft{false};
};

} // namespace faifocode::daemon
