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

// Where the passes over the cuts stand, in memory: the one after row `afterRow` is next, and
// `unfinished` goes on at table `table`. Rows are reused, so a cut is told apart by what it cuts.
struct HistoryCutPosition {
    qint64 afterRow{0};
    HistoryCut unfinished;
    int table{0};
};

// A provider thread of such a conversation that still has to be deleted.
struct HistoryCutThread {
    qint64 row{0};
    QString provider;
    QString threadId;
    QString sessionId;
    qint64 teamId{0};
};

// Where the current context of a conversation starts after a team refresh, kept history or not.
// Nothing at or before `cursor` is written into a transcript again.
struct ContextFloor {
    qint64 cursor{0};
    // The provider the conversation was on then: the transcript starts from it.
    QString adapter;
};

struct HistoryCutStatus {
    QString sessionId;
    // The local history is gone; only a provider thread is left.
    bool providerOnly{false};
};

} // namespace faifocode::daemon
