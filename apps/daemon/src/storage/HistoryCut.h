#pragma once

#include <QString>

namespace faifocode::daemon {

// The history of one conversation up to `cursor` (events) and `cutAt` (what has only a time),
// to be deleted while the conversation lives on.
struct HistoryCut {
    QString sessionId;
    qint64 generation{1};
    qint64 teamId{0};
    qint64 cursor{0};
    QString cutAt;
};

// A provider thread of such a conversation that still has to be deleted.
struct HistoryCutThread {
    QString provider;
    QString threadId;
    QString sessionId;
    qint64 teamId{0};
};

struct HistoryCutStatus {
    QString sessionId;
    // The local history is gone; only a provider thread is left.
    bool providerOnly{false};
};

} // namespace faifocode::daemon
