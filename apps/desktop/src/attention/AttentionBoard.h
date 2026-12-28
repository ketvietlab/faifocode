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
// windows on one machine report the same daemon, so the later report stands. It writes to a
// conversation or a team only when the user asks on the page, through the window that reports it.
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
    // What became of an action at its source. An empty code is success.
    struct Outcome final {
        QString code;
        QString message;

        [[nodiscard]] bool succeeded() const { return code.isEmpty(); }
        // What was asked is no longer what was shown: nothing was sent.
        [[nodiscard]] bool stale() const;
    };
    using Done = std::function<void(const Outcome& outcome)>;
    // What a window can do at the source of its machine; a member is empty where it cannot.
    struct Actions final {
        std::function<void(const Destination& destination, const Reply& reply, Done done)> answer;
        std::function<void(const Destination& destination, Done done)> markDone;
        std::function<void(const Entry& entry)> markRead;
    };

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
    void publish(QObject* owner, const Source& source, Opener opener, Actions actions = {});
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

    // Opens a fact where it happened, in `preferred` when that window shows the machine. It keeps
    // waiting until its source moves on.
    bool open(const QString& entryKey, const QString& factId, const QString& sessionId = {},
              QObject* preferred = nullptr);
    // The same for something that may have left the list since, such as a question just answered.
    bool open(const Destination& destination, QObject* preferred = nullptr);

    // Whether a window that shows the entry's machine can do this; false while it is offline.
    [[nodiscard]] bool canAnswer(const QString& entryKey) const;
    [[nodiscard]] bool canMarkDone(const QString& entryKey) const;
    [[nodiscard]] bool canMarkRead(const QString& entryKey) const;
    // Sends one of the replies of a question or team decision, if it still is the one with
    // `identity` (Question::identity). `done` is always called, at once or later.
    void answer(const QString& entryKey, const QString& factId, const QString& replyId,
                const QString& identity, Done done);
    // Puts a conversation's question away without a reply.
    void markDone(const QString& entryKey, const QString& factId, const QString& identity,
                  Done done);
    void markRead(const QString& entryKey);
    // A window put this pull request ("owner/name#4") in front of the user: its new comments
    // count as read. Opening is not enough, as the list it opens may no longer have it.
    void pullRequestShown(const QString& reference);
    // Puts failures away on this computer and returns what restore() brings back.
    QStringList dismiss(const QString& entryKey, const QStringList& factIds);
    void restore(const QStringList& dismissed);

    // Tests start each case from an empty board.
    void resetForTesting();

    static const QString kLocalMachine;

  signals:
    void changed();

  private:
    struct Window final {
        QPointer<QObject> owner;
        Opener open;
        Actions actions;
    };
    struct Reported final {
        Machine machine;
        Source source;
        QList<Entry> entries;
        // Windows showing the machine, the one that reported last first.
        QList<Window> windows;
    };

    void rebuild(Reported& reported);
    void announce();
    [[nodiscard]] const Entry* entry(const QString& key) const;
    // The window that shows the machine and has `member` among its actions.
    template <typename Member>
    [[nodiscard]] const Window* actor(const QString& entryKey, Member member) const;

    Memory memory_;
    PullRequestTracker* tracker_;
    QPointer<remote::DaemonClient> daemon_;
    // In the order the machines first reported; This Mac first.
    QList<Reported> reported_;
    QList<Entry> announcedEntries_;
    QList<Machine> announcedMachines_;
};

} // namespace faifocode::attention
