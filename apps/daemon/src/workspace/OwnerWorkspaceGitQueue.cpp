#include "workspace/OwnerWorkspaceGitQueue.h"

#include "workspace/OwnerWorkspaceGit.h"

#include <QDir>
#include <QSet>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace faifocode::daemon {
namespace {

// Longer than any client listens.
constexpr int maximumClientTimeoutMs = 3'600'000;
constexpr int maximumWaitMs = 15'000;
// Starting Git, and the answer's way back over SSH.
constexpr int answerMarginMs = 1'000;

QJsonObject refusal(const char* code, const char* message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QJsonObject busy() {
    return refusal("git_busy", "Git is still busy on this machine, so this command did not run. "
                               "Try again in a moment.");
}

QJsonObject notLocatedInTime() {
    return refusal("git_expired", "The machine ran out of time before it found the checkout for "
                                  "this Git command, so nothing was changed. Try again.");
}

// The request can hold any number, whole or not, so it is bounded before it is used. Anything that
// is not a number counts as unstated.
int clientTimeout(const OwnerWorkspaceGitQueue::Operation& operation, const QJsonValue& timeout) {
    return int(std::clamp<double>(timeout.toDouble(operation.unstatedTimeoutMs), 0,
                                  maximumClientTimeoutMs));
}

int waitWithin(const OwnerWorkspaceGitQueue::Operation& operation, const qint64 listeningMs) {
    return int(
        std::clamp<qint64>(listeningMs - operation.runMs - answerMarginMs, 0, maximumWaitMs));
}

} // namespace

OwnerWorkspaceGitQueue::OwnerWorkspaceGitQueue(Registered registered, QObject* parent)
    : OwnerWorkspaceGitQueue(std::move(registered), runOwnerWorkspaceGit, parent) {}

OwnerWorkspaceGitQueue::OwnerWorkspaceGitQueue(Registered registered, Execute execute,
                                               QObject* parent, Clock clock)
    : QObject(parent), registered_(std::move(registered)), execute_(std::move(execute)),
      clock_(std::move(clock)) {
    pool_.setMaxThreadCount(maximumRunning);
}

OwnerWorkspaceGitQueue::~OwnerWorkspaceGitQueue() = default;

int OwnerWorkspaceGitQueue::waitMilliseconds(const QJsonObject& request) {
    return waitMilliseconds(Operation{}, request.value("timeout_ms"));
}

int OwnerWorkspaceGitQueue::waitMilliseconds(const Operation& operation,
                                             const QJsonValue& timeout) {
    return waitWithin(operation, clientTimeout(operation, timeout));
}

void OwnerWorkspaceGitQueue::run(const quint64 connection, const QJsonObject& request, Reply reply,
                                 const std::chrono::steady_clock::time_point arrived) {
    Operation operation;
    operation.path = request.value("path").toString();
    operation.change = changesOwnerWorkspace(request);
    operation.prepare = [this, request](const Release&) {
        return [execute = execute_, roots = registered_(), request](const QDeadlineTimer answerBy) {
            return execute(roots, request, answerBy);
        };
    };
    run(connection, std::move(operation), request.value("timeout_ms"), std::move(reply), arrived);
}

void OwnerWorkspaceGitQueue::run(const quint64 connection, Operation operation,
                                 const QJsonValue& timeout, Reply reply,
                                 const std::chrono::steady_clock::time_point arrived) {
    const auto unread =
        std::chrono::ceil<std::chrono::milliseconds>(std::chrono::steady_clock::now() - arrived);
    const qint64 listening = clientTimeout(operation, timeout) - qint64(unread.count());
    const qint64 answerWithin = listening - answerMarginMs;
    if (answerWithin <= 0) {
        // Even with a slot free: the client reports a failure before an answer could reach it.
        reply(refusal("git_expired", "This Git command reached the machine too late, so it did "
                                     "not run. Try again."));
        return;
    }
    const int wait = waitWithin(operation, listening);
    if (operation.locate && wait == 0) {
        reply(notLocatedInTime());
        return;
    }
    const quint64 id = ++nextId_;
    const std::chrono::milliseconds now = clock_();
    // One checkout can be written in more than one way, such as with a slash at the end.
    waiting_.append({id, connection, QDir::cleanPath(operation.path), operation.change,
                     std::move(operation.locate), operation.locateMs, false,
                     std::move(operation.prepare), std::move(reply), QDeadlineTimer(wait),
                     QDeadlineTimer(answerWithin), now + std::chrono::milliseconds(wait),
                     now + std::chrono::milliseconds(answerWithin)});
    startWaiting(id);
    // Everything that can start has started, so a command still last in line has to wait, unless
    // its checkout is being looked up.
    if (waiting_.isEmpty() || waiting_.constLast().id != id)
        return;
    if (!waiting_.constLast().locating && (wait == 0 || waiting_.size() > maximumWaiting)) {
        const Command refused = waiting_.takeLast();
        refused.reply(busy());
        return;
    }
    QTimer::singleShot(wait, this, [this, id] { expire(id); });
}

void OwnerWorkspaceGitQueue::connectionClosed(const quint64 connection) {
    QList<Command> dropped;
    for (qsizetype index = 0; index < waiting_.size();) {
        if (waiting_.at(index).connection == connection)
            dropped.append(waiting_.takeAt(index));
        else
            ++index;
    }
    if (!dropped.isEmpty())
        startWaiting();
    // The client has already told its user that the connection was lost.
    for (const Command& command : std::as_const(dropped))
        command.reply(
            refusal("git_cancelled", "The connection closed before this Git command ran."));
}

bool OwnerWorkspaceGitQueue::overdue(const Command& command) const {
    return command.startBy.hasExpired() || clock_() >= command.startByClock;
}

void OwnerWorkspaceGitQueue::startWaiting(const quint64 arriving) {
    // Commands behind a change to the same checkout, running or started here, keep their place.
    QSet<QString> held(changing_.keyBegin(), changing_.keyEnd());
    // Behind a change whose checkout is not known yet, which can be any.
    bool anyHeld = false;
    for (qsizetype index = 0; index < waiting_.size() && running_ < maximumRunning;) {
        Command& next = waiting_[index];
        // An overdue command is left to its timer, which a busy event loop or sleep can delay.
        if (next.id != arriving && overdue(next)) {
            ++index;
            continue;
        }
        if (next.locate) {
            if (!next.locating)
                startLocating(next);
            anyHeld = true;
            ++index;
            continue;
        }
        if (held.contains(next.path) || (next.change && anyHeld)) {
            // What was sent after a change keeps waiting for it.
            if (next.change)
                held.insert(next.path);
            ++index;
            continue;
        }
        if (next.change)
            held.insert(next.path);
        start(waiting_.takeAt(index));
    }
}

void OwnerWorkspaceGitQueue::start(Command command) {
    ++running_;
    if (command.change)
        changing_.insert(command.path, command.id);
    // Time asleep while it waited is gone for its answer too.
    const auto left = std::max(command.answerByClock - clock_(), std::chrono::milliseconds::zero());
    if (left < command.answerBy.remainingTimeAsDuration())
        command.answerBy = QDeadlineTimer(left);
    const Release releaseEarly = [this, id = command.id, path = command.path] {
        QMetaObject::invokeMethod(
            this, [this, id, path] { release(id, path); }, Qt::QueuedConnection);
    };
    pool_.start([this, work = command.prepare(releaseEarly), command = std::move(command)] {
        const QJsonObject result = work(command.answerBy);
        // The destructor waits for this thread, and drops the event if it was not delivered.
        QMetaObject::invokeMethod(
            this, [this, command, result] { finish(command, result); }, Qt::QueuedConnection);
    });
}

void OwnerWorkspaceGitQueue::startLocating(Command& command) {
    ++running_;
    command.locating = true;
    const quint64 id = command.id;
    pool_.start([this, id, locate = command.locate] {
        const Located result = locate();
        QMetaObject::invokeMethod(
            this, [this, id, result] { located(id, result); }, Qt::QueuedConnection);
    });
    // The end of its time to wait has its own timer.
    if (command.startBy.remainingTime() > command.locateMs)
        QTimer::singleShot(command.locateMs, this, [this, id] {
            const auto waiting = waitingCommand(id);
            if (waiting != waiting_.end() && waiting->locating)
                expire(id);
        });
}

void OwnerWorkspaceGitQueue::located(const quint64 id, const Located& result) {
    --running_;
    const auto command = waitingCommand(id);
    if (command != waiting_.end()) {
        if (!result.refusal.isEmpty() || overdue(*command)) {
            const Reply reply = command->reply;
            waiting_.erase(command);
            startWaiting();
            reply(result.refusal.isEmpty() ? notLocatedInTime() : result.refusal);
            return;
        }
        command->path = QDir::cleanPath(result.path);
        command->locate = {};
        command->locating = false;
    }
    startWaiting();
}

void OwnerWorkspaceGitQueue::finish(const Command& command, const QJsonObject& result) {
    --running_;
    release(command.id, command.path);
    command.reply(result);
    if (result.value("changed").toBool())
        emit changed(command.path);
}

void OwnerWorkspaceGitQueue::release(const quint64 id, const QString& path) {
    // After an early release, another change may hold the checkout by now.
    if (changing_.value(path) == id)
        changing_.remove(path);
    startWaiting();
}

void OwnerWorkspaceGitQueue::expire(const quint64 id) {
    const auto command = waitingCommand(id);
    if (command == waiting_.end())
        return;
    const Reply reply = command->reply;
    const bool locating = command->locating;
    waiting_.erase(command);
    // Changes sent after it no longer wait for its checkout to be known.
    startWaiting();
    reply(locating ? notLocatedInTime() : busy());
}

QList<OwnerWorkspaceGitQueue::Command>::iterator
OwnerWorkspaceGitQueue::waitingCommand(const quint64 id) {
    return std::find_if(waiting_.begin(), waiting_.end(),
                        [id](const Command& waiting) { return waiting.id == id; });
}

} // namespace faifocode::daemon
