#include "workspace/OwnerWorkspaceGitQueue.h"

#include "workspace/OwnerWorkspaceGit.h"

#include <QDir>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace faifocode::daemon {
namespace {

// Clients from before `timeout_ms` stop listening after 20 seconds.
constexpr int unstatedClientTimeoutMs = 20'000;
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

// The request can hold any number, whole or not, so it is bounded before it is used. Anything that
// is not a number counts as unstated.
int clientTimeout(const QJsonObject& request) {
    const double stated = request.value("timeout_ms").toDouble(unstatedClientTimeoutMs);
    return int(std::clamp<double>(stated, 0, maximumClientTimeoutMs));
}

} // namespace

OwnerWorkspaceGitQueue::OwnerWorkspaceGitQueue(Registered registered, QObject* parent)
    : OwnerWorkspaceGitQueue(std::move(registered), runOwnerWorkspaceGit, parent) {}

OwnerWorkspaceGitQueue::OwnerWorkspaceGitQueue(Registered registered, Execute execute,
                                               QObject* parent)
    : QObject(parent), registered_(std::move(registered)), execute_(std::move(execute)) {
    pool_.setMaxThreadCount(maximumRunning);
}

OwnerWorkspaceGitQueue::~OwnerWorkspaceGitQueue() = default;

int OwnerWorkspaceGitQueue::waitMilliseconds(const QJsonObject& request) {
    const int spare = clientTimeout(request) - ownerWorkspaceGitTimeoutMs - answerMarginMs;
    return std::clamp(spare, 0, maximumWaitMs);
}

void OwnerWorkspaceGitQueue::run(const quint64 connection, const QJsonObject& request,
                                 Reply reply) {
    const int answerWithin = clientTimeout(request) - answerMarginMs;
    if (answerWithin <= 0) {
        // Even with a slot free: the client reports a failure before an answer could reach it.
        reply(refusal("git_expired", "This Git command reached the machine too late, so it did "
                                     "not run. Try again."));
        return;
    }
    const int wait = waitMilliseconds(request);
    const quint64 id = ++nextId_;
    // One checkout can be written in more than one way, such as with a slash at the end.
    waiting_.append({id, connection, QDir::cleanPath(request.value("path").toString()),
                     changesOwnerWorkspace(request), request, std::move(reply),
                     QDeadlineTimer(wait), QDeadlineTimer(answerWithin)});
    startWaiting(id);
    // Everything that can start has started, so a command still last in line has to wait.
    if (waiting_.isEmpty() || waiting_.constLast().id != id)
        return;
    if (wait == 0 || waiting_.size() > maximumWaiting) {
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
    // The client has already told its user that the connection was lost.
    for (const Command& command : std::as_const(dropped))
        command.reply(
            refusal("git_cancelled", "The connection closed before this Git command ran."));
}

void OwnerWorkspaceGitQueue::startWaiting(const quint64 arriving) {
    // Commands behind a change to the same checkout, running or started here, keep their place.
    QSet<QString> held = changing_;
    for (qsizetype index = 0; index < waiting_.size() && running_ < maximumRunning;) {
        const Command& next = waiting_.at(index);
        // An overdue command is left to its timer, which a busy event loop can delay.
        const bool overdue = next.id != arriving && next.startBy.hasExpired();
        if (overdue || held.contains(next.path)) {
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
        changing_.insert(command.path);
    pool_.start([this, roots = registered_(), command = std::move(command)] {
        const QJsonObject result = execute_(roots, command.request, command.answerBy);
        // The destructor waits for this thread, and drops the event if it was not delivered.
        QMetaObject::invokeMethod(
            this, [this, command, result] { finish(command, result); }, Qt::QueuedConnection);
    });
}

void OwnerWorkspaceGitQueue::finish(const Command& command, const QJsonObject& result) {
    --running_;
    if (command.change)
        changing_.remove(command.path);
    startWaiting();
    command.reply(result);
    if (result.value("changed").toBool())
        emit changed(command.path);
}

void OwnerWorkspaceGitQueue::expire(const quint64 id) {
    const auto command = std::find_if(waiting_.begin(), waiting_.end(),
                                      [id](const Command& waiting) { return waiting.id == id; });
    if (command == waiting_.end())
        return;
    const Reply reply = command->reply;
    waiting_.erase(command);
    reply(busy());
}

} // namespace faifocode::daemon
