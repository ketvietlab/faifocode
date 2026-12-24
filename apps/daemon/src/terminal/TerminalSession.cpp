#include "terminal/TerminalSession.h"

#include <QSocketNotifier>
#include <QUuid>

#include <algorithm>
#include <cerrno>
#include <utility>

#if defined(Q_OS_UNIX)
#include <unistd.h>
#endif

namespace faifocode::daemon::terminal {
namespace {

constexpr qsizetype readBytes = 8 * 1024;
constexpr int endingStepMs = 50;
constexpr int hungUpRetryMs = 250;
constexpr int repaintMs = 50;
// After SIGKILL: a process stuck in the kernel does not keep the session forever.
constexpr int abandonMs = 5'000;

QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

QJsonValue base64(const QByteArray& bytes) { return QString::fromLatin1(bytes.toBase64()); }

qint64 readSome(const int descriptor, char* buffer, const qsizetype size) {
#if defined(Q_OS_UNIX)
    ssize_t count = 0;
    do {
        count = ::read(descriptor, buffer, static_cast<size_t>(size));
    } while (count < 0 && errno == EINTR);
    if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
        return -1;
    return count < 0 ? 0 : count; // EIO: every program closed the terminal.
#else
    Q_UNUSED(descriptor)
    Q_UNUSED(buffer)
    Q_UNUSED(size)
    return 0;
#endif
}

qint64 writeSome(const int descriptor, const QByteArray& bytes) {
#if defined(Q_OS_UNIX)
    ssize_t count = 0;
    do {
        count = ::write(descriptor, bytes.constData(), static_cast<size_t>(bytes.size()));
    } while (count < 0 && errno == EINTR);
    return count;
#else
    Q_UNUSED(descriptor)
    Q_UNUSED(bytes)
    return -1;
#endif
}

} // namespace

TerminalSession::TerminalSession(std::unique_ptr<HostShell> shell, QString directory,
                                 const Grid grid, const TerminalLimits& limits, Ports ports,
                                 QObject* parent)
    : QObject(parent), id_(newId()), shell_(std::move(shell)), directory_(std::move(directory)),
      shellPath_(shell_->path()), grid_(grid), limits_(limits), ports_(std::move(ports)),
      history_(limits.historyBytes, grid), startedAt_(QDateTime::currentDateTimeUtc()) {
    readable_ = new QSocketNotifier(shell_->terminal(), QSocketNotifier::Read, this);
    connect(readable_, &QSocketNotifier::activated, this, &TerminalSession::readTerminal);
    writable_ = new QSocketNotifier(shell_->terminal(), QSocketNotifier::Write, this);
    writable_->setEnabled(false);
    connect(writable_, &QSocketNotifier::activated, this, &TerminalSession::writeTerminal);
    connect(&exitPoll_, &QTimer::timeout, this, &TerminalSession::shellMayHaveExited);
    if (shell_->exitDescriptor() >= 0) {
        exited_ = new QSocketNotifier(shell_->exitDescriptor(), QSocketNotifier::Read, this);
        connect(exited_, &QSocketNotifier::activated, this, &TerminalSession::shellMayHaveExited);
    } else {
        exitPoll_.start(hungUpRetryMs);
    }
    stall_.setSingleShot(true);
    stall_.setInterval(limits_.stallMs);
    connect(&stall_, &QTimer::timeout, this, [this] {
        stalled_ = true;
        updateReading();
    });
    ending_.setInterval(endingStepMs);
    connect(&ending_, &QTimer::timeout, this, &TerminalSession::continueEnding);
    unusedFor_.start();
}

TerminalSession::~TerminalSession() {
    // Before the shell closes the descriptors they watch.
    delete readable_;
    delete writable_;
    delete exited_;
}

QJsonObject TerminalSession::describe() const {
    QJsonObject result{{"terminal_id", id_},
                       {"path", directory_},
                       {"shell", shellPath_},
                       {"started_at", startedAt_.toString(Qt::ISODateWithMs)},
                       {"attached", !attachment_.isEmpty()},
                       {"rows", grid_.rows},
                       {"columns", grid_.columns},
                       {"output_start", history_.start()},
                       {"output_end", history_.end()},
                       {"state", state_ == State::Exited ? "exited" : "running"}};
    if (state_ == State::Exited) {
        result.insert("exit_code", exit_.code);
        result.insert("signal", exit_.signal);
    } else {
        result.insert("program", shell_->foregroundProgram());
    }
    return result;
}

QJsonObject TerminalSession::attach(const quint64 connection, const std::optional<qint64> offset,
                                    const std::optional<Grid> grid, Client client) {
    attachment_ = newId();
    client_ = std::move(client);
    connection_ = connection;
    exitSent_ = false;
    stalled_ = false;
    stall_.stop();
    if (grid)
        setGrid(*grid);
    liveOffset_ = history_.end();
    replay_ = !offset || *offset < history_.start() || *offset > history_.end();
    sent_ = acknowledged_ = replay_ ? history_.replayStart() : *offset;
    if (replay_)
        repaint();
    ready_ = false;
    QTimer::singleShot(0, this, [this, attachment = attachment_] {
        if (attachment != attachment_)
            return;
        ready_ = true;
        pump();
    });
    return {{"terminal_id", id_},         {"attachment_id", attachment_},
            {"reset", replay_},           {"offset", sent_},
            {"live_offset", liveOffset_}, {"input_offset", inputOffset_},
            {"paste_open", pasteOpen_},   {"rows", grid_.rows},
            {"columns", grid_.columns},   {"path", directory_},
            {"shell", shellPath_},        {"no_new_privileges", HostShell::noNewPrivileges()}};
}

void TerminalSession::detach(const QString& reason) {
    if (attachment_.isEmpty())
        return;
    const QString attachment = std::exchange(attachment_, {});
    const quint64 connection = std::exchange(connection_, 0);
    client_ = {};
    sent_ = acknowledged_ = 0;
    ready_ = false;
    stalled_ = false;
    stall_.stop();
    unusedFor_.start();
    if (!reason.isEmpty())
        ports_.send(connection, QStringLiteral("pty.detached"),
                    {{"terminal_id", id_}, {"attachment_id", attachment}, {"reason", reason}});
    updateReading();
}

bool TerminalSession::acknowledge(const qint64 offset) {
    if (offset > sent_)
        return false;
    if (offset <= acknowledged_)
        return true; // Late, as after a replay started over.
    acknowledged_ = offset;
    stalled_ = false;
    stall_.stop();
    return true;
}

void TerminalSession::setGrid(const Grid grid) {
    if (grid == grid_)
        return;
    grid_ = grid;
    history_.setGrid(grid);
    if (state_ != State::Exited)
        shell_->setGrid(grid);
}

TerminalSession::Input TerminalSession::write(const qint64 offset, const QByteArray& bytes) {
    if (offset != inputOffset_)
        return Input::Gap;
    if (input_.size() + bytes.size() > limits_.pendingInputBytes)
        return Input::Full;
    inputOffset_ += bytes.size();
    followPaste(bytes);
    input_ += bytes;
    writeTerminal();
    return Input::Accepted;
}

// A client can be lost between the start and the end of a bracketed paste. The next one is told, so
// that it can end the paste: until then the shell takes every key as pasted text.
void TerminalSession::followPaste(const QByteArray& bytes) {
    const QByteArray seen = pasteTail_ + bytes;
    const qsizetype opened = seen.lastIndexOf("\x1b[200~");
    const qsizetype closed = seen.lastIndexOf("\x1b[201~");
    if (opened >= 0 || closed >= 0)
        pasteOpen_ = opened > closed;
    pasteTail_ = seen.right(5); // One byte less than a marker.
}

void TerminalSession::writeTerminal() {
    while (!input_.isEmpty() && state_ != State::Exited) {
        const qint64 count = writeSome(shell_->terminal(), input_);
        if (count <= 0)
            break;
        input_.remove(0, static_cast<qsizetype>(count));
    }
    if (writable_ != nullptr)
        writable_->setEnabled(!input_.isEmpty());
}

bool TerminalSession::clientIsBehind() const {
    return !attachment_.isEmpty() &&
           history_.end() - acknowledged_ >= limits_.sessionUnacknowledged;
}

void TerminalSession::updateReading() {
    if (readable_ == nullptr)
        return;
    const bool behind = clientIsBehind();
    if (!behind)
        stall_.stop();
    else if (!stalled_ && !stall_.isActive())
        stall_.start();
    readable_->setEnabled(!budgetSpent_ && !hungUp_ && (!behind || stalled_));
}

void TerminalSession::readTerminal() {
    const qsizetype allowed = ports_.takeBudget(readBytes);
    ports_.requestTick();
    if (allowed <= 0) {
        budgetSpent_ = true;
        updateReading();
        return;
    }
    QByteArray bytes(allowed, Qt::Uninitialized);
    const qint64 count = readSome(shell_->terminal(), bytes.data(), allowed);
    if (count > 0) {
        bytes.truncate(static_cast<qsizetype>(count));
        history_.append(bytes);
        pump();
    } else if (count == 0) {
        // Usually the end of the shell. A shell that closed its terminal may open it again.
        hungUp_ = true;
        shellMayHaveExited();
        QTimer::singleShot(hungUpRetryMs, this, [this] {
            hungUp_ = false;
            updateReading();
        });
    }
    updateReading();
}

void TerminalSession::beginTick() {
    budgetSpent_ = false;
    sentThisTick_ = false;
    updateReading();
}

void TerminalSession::beginReplay() {
    replay_ = true;
    stalled_ = false;
    stall_.stop();
    liveOffset_ = history_.end();
    repaint();
    // What was on its way no longer counts, which leaves room for the others too.
    ports_.requestTick();
}

// Even its own new output waits for its turn: another terminal may have waited longer.
void TerminalSession::pump() {
    if (!attachment_.isEmpty())
        ports_.share(connection_);
    updateReading();
}

bool TerminalSession::sendNext() {
    const bool sent = sendWaiting();
    updateReading();
    return sent;
}

bool TerminalSession::sendWaiting() {
    if (attachment_.isEmpty() || !ready_)
        return false;
    if (!replay_ && sent_ < history_.start()) {
        // The client was behind for so long that output it never got is gone. It starts over
        // once it answers: until then its connection may be dead. One that owes no answer
        // here only waits for the room that other terminals of its connection take.
        if (stalled_ && unacknowledged() > 0)
            return false;
        if (ports_.room(connection_) + unacknowledged() <= 0)
            return false;
        beginReplay();
    }
    if (replay_) {
        // None of it has been sent yet, and the history may have moved on meanwhile.
        sent_ = acknowledged_ = history_.replayStart();
        if (!history_.canReplay() && state_ != State::Exited)
            return false;
    }
    const qint64 waiting = history_.end() - sent_;
    if (waiting > 0 || replay_) {
        // The first output goes out at once; what follows it closely is sent together.
        if (sentThisTick_ && waiting < limits_.eventBytes) {
            ports_.requestTick();
            return false;
        }
        const qint64 allowed =
            std::min({limits_.sessionUnacknowledged - unacknowledged(), ports_.room(connection_),
                      static_cast<qint64>(limits_.eventBytes)});
        if (allowed <= 0)
            return false;
        sendOutput(allowed);
        return true;
    }
    if (exitSent_ || state_ != State::Exited)
        return false;
    exitSent_ = true;
    ports_.send(connection_, QStringLiteral("pty.exited"),
                {{"terminal_id", id_},
                 {"attachment_id", attachment_},
                 {"offset", history_.end()},
                 {"exit_code", exit_.code},
                 {"signal", exit_.signal}});
    return false;
}

void TerminalSession::sendOutput(const qint64 allowed) {
    Grid grid;
    const QByteArray bytes = history_.read(sent_, static_cast<qsizetype>(allowed), &grid);
    QJsonObject event{{"terminal_id", id_},      {"attachment_id", attachment_},
                      {"offset", sent_},         {"rows", grid.rows},
                      {"columns", grid.columns}, {"data", base64(bytes)}};
    if (std::exchange(replay_, false)) {
        event.insert("reset", true);
        event.insert("prologue", base64(history_.prologue()));
        event.insert("live_offset", std::max(liveOffset_, sent_));
    }
    sent_ += bytes.size();
    sentThisTick_ = true;
    ports_.requestTick();
    ports_.send(connection_, QStringLiteral("pty.output"), event);
}

// A replay whose start is missing, or that shows a full-screen program, cannot rebuild the
// screen by itself. A size change makes such a program draw it again.
void TerminalSession::repaint() {
    if (state_ != State::Running || (history_.start() == 0 && !history_.alternateScreen()))
        return;
    shell_->setGrid({grid_.rows - 1, grid_.columns});
    QTimer::singleShot(repaintMs, this, [this] {
        if (state_ != State::Exited)
            shell_->setGrid(grid_);
    });
}

void TerminalSession::shellMayHaveExited() {
    if (state_ == State::Running && shell_->exit())
        beginEnding();
}

void TerminalSession::end() {
    if (state_ == State::Running)
        beginEnding();
}

void TerminalSession::beginEnding() {
    state_ = State::Ending;
    exitPoll_.stop();
    if (exited_ != nullptr)
        exited_->setEnabled(false);
    shell_->hangUp();
    endingFor_.start();
    ending_.start();
    QTimer::singleShot(0, this, &TerminalSession::continueEnding);
}

void TerminalSession::continueEnding() {
    if (state_ != State::Ending)
        return;
    const qint64 elapsed = endingFor_.elapsed();
    const auto step = elapsed < limits_.hangUpGraceMs               ? HostShell::Ending::Wait
                      : elapsed < limits_.hangUpGraceMs + abandonMs ? HostShell::Ending::Kill
                                                                    : HostShell::Ending::Abandon;
    if (shell_->endStep(step))
        finish();
}

void TerminalSession::finish() {
    ending_.stop();
    exit_ = shell_->exit().value_or(ShellExit{});
    // What the programs wrote before they ended is still in the terminal.
    QByteArray bytes(readBytes, Qt::Uninitialized);
    for (qsizetype total = 0; total < limits_.historyBytes;) {
        const qint64 count = readSome(shell_->terminal(), bytes.data(), bytes.size());
        if (count <= 0)
            break;
        history_.append(bytes.first(static_cast<qsizetype>(count)));
        total += static_cast<qsizetype>(count);
    }
    state_ = State::Exited;
    delete std::exchange(readable_, nullptr);
    delete std::exchange(writable_, nullptr);
    delete std::exchange(exited_, nullptr);
    shell_.reset();
    input_ = {};
    stall_.stop();
    unusedFor_.start();
    pump();
    emit ended();
}

bool TerminalSession::expired() {
    if (!attachment_.isEmpty() || state_ == State::Ending)
        return false;
    if (state_ == State::Running && shell_->busy()) {
        unusedFor_.start();
        return false;
    }
    return unusedFor_.elapsed() >= limits_.detachedMs;
}

} // namespace faifocode::daemon::terminal
