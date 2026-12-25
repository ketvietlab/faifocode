#pragma once

#include "SleepClock.h"
#include "workspace/OwnerWorkspaceGit.h"

#include <QDeadlineTimer>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QThreadPool>

#include <chrono>
#include <functional>

namespace faifocode::daemon {

// Runs the owner's `git.*` commands off the event loop, a few at a time. A command that finds
// every slot taken waits its turn, for as long as its client still listens for the answer.
//
// Commands start in the order they arrived. A change (stage, unstage, commit, discard) runs alone
// among the changes of its checkout, and commands sent after it wait until it is done. A new
// worktree holds them only until it has read the commit it starts from. A command that is refused,
// or whose client left while it waited, has not run and never will.
//
// The checkout of a change can take a slow disk to find. The command keeps its place while a worker
// looks, and until then no change sent after it starts, in any checkout: which of them share a
// repository is not known without the disk either. Reads go on.
class OwnerWorkspaceGitQueue final : public QObject {
    Q_OBJECT

  public:
    using Registered = std::function<QStringList()>;
    // The last argument is when the answer has to be ready, for the client to still get it.
    using Execute =
        std::function<QJsonObject(const QStringList&, const QJsonObject&, QDeadlineTimer)>;
    using Reply = std::function<void(const QJsonObject&)>;
    // Runs on a worker thread. The deadline is as for Execute.
    using Work = std::function<QJsonObject(QDeadlineTimer)>;
    // Time that also passes while the machine sleeps, which QDeadlineTimer leaves out on Linux.
    using Clock = std::function<std::chrono::milliseconds()>;
    // Lets the commands behind a change start before it is done. Any thread may call it.
    using Release = std::function<void()>;

    // Where a change belongs, or, when `refusal` is set, the answer that ends the command.
    struct Located final {
        QString path;
        QJsonObject refusal;
    };

    struct Operation final {
        // The checkout it reads or changes. Reads wait for earlier changes there, but hold nothing.
        QString path;
        bool change{false};
        // For a change whose checkout is not known yet: finds what `path` is. It runs on a worker,
        // in one of the slots, before the command's turn and within its time to wait, for at most
        // `locateMs`. A read of the disk cannot be stopped: one that takes longer keeps its slot
        // until it returns, and its result is dropped.
        std::function<Located()> locate;
        int locateMs{10'000};
        // Called on the event loop when its turn comes, so it sees the state of that moment.
        std::function<Work(const Release&)> prepare;
        // Kept free of waiting: the time it may take once it runs.
        int runMs{ownerWorkspaceGitTimeoutMs};
        // How long a client listens that does not say so. Those from before `timeout_ms` stop
        // after 20 seconds.
        int unstatedTimeoutMs{20'000};
    };

    static constexpr int maximumRunning = 4;
    static constexpr int maximumWaiting = 64;

    // `registered` names the checkouts commands may use. It is read when a command starts, so a
    // checkout removed while the command waited is refused.
    explicit OwnerWorkspaceGitQueue(Registered registered, QObject* parent = nullptr);
    OwnerWorkspaceGitQueue(Registered registered, Execute execute, QObject* parent = nullptr,
                           Clock clock = sleepClockNow);
    // Drops the commands still waiting, unanswered, and lets the running ones finish.
    ~OwnerWorkspaceGitQueue() override;

    // `connection` is the socket the request came on, not the client's own id: a client keeps its
    // id when it reconnects, and the old socket can close after the new one is in use.
    // `arrived` is when the request reached this machine, however long it then lay unread: the
    // client's time runs from there. Every deadline of the command is set from it once, here.
    void run(quint64 connection, const QJsonObject& request, Reply reply,
             std::chrono::steady_clock::time_point arrived = std::chrono::steady_clock::now());
    // The same for another operation; `timeout` is the request's `timeout_ms`.
    void run(quint64 connection, Operation operation, const QJsonValue& timeout, Reply reply,
             std::chrono::steady_clock::time_point arrived = std::chrono::steady_clock::now());
    void connectionClosed(quint64 connection);

    // How long a request may wait: what its client's `timeout_ms` leaves once the command's own
    // time budget is set aside, so the answer arrives before the client gives up.
    [[nodiscard]] static int waitMilliseconds(const QJsonObject& request);
    [[nodiscard]] static int waitMilliseconds(const Operation& operation,
                                              const QJsonValue& timeout);

  signals:
    // A command changed the index or the history of the checkout at `path`.
    void changed(const QString& path);

  private:
    struct Command final {
        quint64 id{0};
        quint64 connection{0};
        QString path;
        bool change{false};
        // Set until `path` is known.
        std::function<Located()> locate;
        int locateMs{0};
        bool locating{false};
        std::function<Work(const Release&)> prepare;
        Reply reply;
        QDeadlineTimer startBy;
        QDeadlineTimer answerBy;
        // The same two moments on `clock_`: sooner when the machine sleeps meanwhile.
        std::chrono::milliseconds startByClock{0};
        std::chrono::milliseconds answerByClock{0};
    };

    [[nodiscard]] bool overdue(const Command& command) const;
    // Starts what can start. `arriving` is a command that has not waited yet, if there is one.
    void startWaiting(quint64 arriving = 0);
    void start(Command command);
    void startLocating(Command& command);
    // The lookup for command `id` has ended. The command can be gone by then.
    void located(quint64 id, const Located& result);
    void finish(const Command& command, const QJsonObject& result);
    // Ends the hold of command `id` on the checkout, if it has one, and starts what can start.
    void release(quint64 id, const QString& path);
    void expire(quint64 id);
    // The waiting command `id`, or the end of the list.
    QList<Command>::iterator waitingCommand(quint64 id);

    Registered registered_;
    Execute execute_;
    Clock clock_;
    quint64 nextId_{0};
    int running_{0};
    // Checkouts held by a running change, and the change that holds each.
    QHash<QString, quint64> changing_;
    QList<Command> waiting_;
    // Last, so it waits for running commands while the rest is still there.
    QThreadPool pool_;
};

} // namespace faifocode::daemon
