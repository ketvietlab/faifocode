// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "attention/AttentionMemory.h"
#include "attention/AttentionModel.h"

#include <QDateTime>
#include <QObject>
#include <QPointer>

#include <functional>

namespace faifocode::remote {
class DaemonClient;
}

namespace faifocode::attention {

class PullRequestTracker;

// The app's one Attention list, like WaitingBadge its Dock count: every window reports the rows
// it gives its sidebar, by machine, and every window shows the same entries and counts. Two
// windows on one machine report the same daemon, so the later report stands. It never writes to
// a conversation, a team or GitHub.
class Board final : public QObject {
    Q_OBJECT

  public:
    // What to open: an entry, one of its facts, and the conversation picked for a pull request
    // that several could own (empty otherwise).
    struct Destination final {
        Entry entry;
        Fact fact;
        QString sessionId;
    };
    using Opener = std::function<void(const Destination& destination)>;

    struct Machine final {
        QString id;
        QString name;
        bool online{true};
        // When its rows were last read; what is listed while it is offline is from then.
        QDateTime verifiedAt;

        friend bool operator==(const Machine&, const Machine&) = default;
    };

    static Board& instance();
    explicit Board(QObject* parent = nullptr);
    ~Board() override;

    // The rows `owner` shows for a machine, read while it is connected. `opener` brings the user
    // to a fact in that window.
    void publish(QObject* owner, const Source& source, Opener opener);
    // The machine cannot be read now: its entries stay as they were last verified. Only the
    // window that reported it last says so.
    void setOffline(QObject* owner, const QString& machineId);
    // The window is closing, or stopped showing `machineId`. A machine no other window shows
    // leaves the list.
    void forget(QObject* owner, const QString& machineId = {});

    // The daemon of This Mac, whose teams and checkouts have pull requests to follow. Each of
    // its windows offers its connection; the first is used until that window closes.
    void followPullRequests(remote::DaemonClient* daemon);
    [[nodiscard]] PullRequestTracker* pullRequests() const { return tracker_; }

    [[nodiscard]] QList<Entry> entries() const;
    [[nodiscard]] QList<Machine> machines() const;
    [[nodiscard]] bool isOnline(const QString& machineId) const;
    [[nodiscard]] Counts total() const;
    // By repository path, for one machine's sidebar.
    [[nodiscard]] QHash<QString, Counts> repositoryCounts(const QString& machineId) const;

    // Opens a fact where it happened, in `preferred` when that window shows the machine. It keeps
    // waiting until its source moves on.
    bool open(const QString& entryKey, const QString& factId, const QString& sessionId = {},
              QObject* preferred = nullptr);
    // A window put this pull request ("owner/name#4") in front of the user: its new comments
    // count as read. Opening is not enough, as the list it opens may no longer have it.
    void pullRequestShown(const QString& reference);
    // Puts a failure away on this computer.
    void dismiss(const QString& entryKey, const QString& factId);

    // Tests start each case from an empty board.
    void resetForTesting();

    static const QString kLocalMachine;

  signals:
    void changed();

  private:
    struct Reported final {
        Machine machine;
        Source source;
        QList<Entry> entries;
        // Windows showing the machine, the one that reported last first.
        QList<std::pair<QPointer<QObject>, Opener>> windows;
    };

    void rebuild(Reported& reported);
    void announce();
    [[nodiscard]] const Entry* entry(const QString& key) const;

    Memory memory_;
    PullRequestTracker* tracker_;
    QPointer<remote::DaemonClient> daemon_;
    // In the order the machines first reported; This Mac first.
    QList<Reported> reported_;
    QList<Entry> announcedEntries_;
    QList<Machine> announcedMachines_;
};

} // namespace faifocode::attention
