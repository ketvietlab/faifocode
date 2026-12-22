#pragma once

#include <QDeadlineTimer>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QThreadPool>

#include <functional>

namespace faifocode::daemon {

// Runs the owner's `git.run` commands off the event loop, a few at a time. A command that finds
// every slot taken waits its turn, for as long as its client still listens for the answer.
//
// Commands start in the order they arrived. A change (stage, unstage, commit) runs alone among
// the changes of its checkout, and commands sent after it wait until it is done. A command that
// is refused, or whose client left while it waited, has not run and never will.
class OwnerWorkspaceGitQueue final : public QObject {
    Q_OBJECT

  public:
    using Registered = std::function<QStringList()>;
    // The last argument is when the answer has to be ready, for the client to still get it.
    using Execute =
        std::function<QJsonObject(const QStringList&, const QJsonObject&, QDeadlineTimer)>;
    using Reply = std::function<void(const QJsonObject&)>;

    static constexpr int maximumRunning = 4;
    static constexpr int maximumWaiting = 64;

    // `registered` names the checkouts commands may use. It is read when a command starts, so a
    // checkout removed while the command waited is refused.
    explicit OwnerWorkspaceGitQueue(Registered registered, QObject* parent = nullptr);
    OwnerWorkspaceGitQueue(Registered registered, Execute execute, QObject* parent = nullptr);
    // Drops the commands still waiting, unanswered, and lets the running ones finish.
    ~OwnerWorkspaceGitQueue() override;

    // `connection` is the socket the request came on, not the client's own id: a client keeps its
    // id when it reconnects, and the old socket can close after the new one is in use.
    void run(quint64 connection, const QJsonObject& request, Reply reply);
    void connectionClosed(quint64 connection);

    // How long a request may wait: what its client's `timeout_ms` leaves once the command's own
    // time budget is set aside, so the answer arrives before the client gives up.
    [[nodiscard]] static int waitMilliseconds(const QJsonObject& request);

  signals:
    // A command changed the index or the history of the checkout at `path`.
    void changed(const QString& path);

  private:
    struct Command final {
        quint64 id{0};
        quint64 connection{0};
        QString path;
        bool change{false};
        QJsonObject request;
        Reply reply;
        QDeadlineTimer startBy;
        QDeadlineTimer answerBy;
    };

    // Starts what can start. `arriving` is a command that has not waited yet, if there is one.
    void startWaiting(quint64 arriving = 0);
    void start(Command command);
    void finish(const Command& command, const QJsonObject& result);
    void expire(quint64 id);

    Registered registered_;
    Execute execute_;
    quint64 nextId_{0};
    int running_{0};
    // Checkouts with a change running.
    QSet<QString> changing_;
    QList<Command> waiting_;
    // Last, so it waits for running commands while the rest is still there.
    QThreadPool pool_;
};

} // namespace faifocode::daemon
