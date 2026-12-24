#pragma once

#include "terminal/TerminalLaunch.h"

#include <QByteArray>
#include <QObject>
#include <QString>

#include <memory>

namespace faifocode {

// The grids a terminal of another machine can have. A size from a connection is only a number
// until it was held to these.
struct PtyGridLimits final {
    static constexpr int minimum = 2;
    static constexpr int maximumRows = 1000;
    static constexpr int maximumColumns = 2000;
};

// How a piece of replayed output is read.
struct PtyReplay final {
    // The parser starts over: what follows is the output still kept, from its beginning.
    bool reset{false};
    // The grid the bytes were written for. It is the parser's only; the terminal keeps its size.
    // Held to PtyGridLimits; not positive when the backend does not know it.
    int rows{0};
    int columns{0};
};

// Where a terminal's bytes come from, behind PtyProcess. By default a pseudo-terminal of this
// computer: POSIX uses forkpty, Windows uses ConPTY. An embedder can pass another one, such as a
// shell that runs on another machine.
//
// Contract, on the owner's thread:
// - `start()` either finishes at once, with isRunning() true when it returns, or returns true with
//   isRunning() false and later emits started() or failed(), once. isRunning() already has its new
//   value when a signal is emitted.
// - outputReceived is delivered by direct connections down to the parser, which has read the bytes
//   when `emit` returns. A backend may then acknowledge or reuse them.
// - Input written before the terminal runs is dropped, never kept for later.
// - A lost connection is not an exit: isRunning() stays true between connectionLost() and
//   connectionRestored(), and input written meanwhile is dropped.
// - A backend that has no room takes nothing of a write(). A paste with its markers is one write().
// - After stop() or detach(), nothing is emitted for that session any more.
class PtyBackend : public QObject {
    Q_OBJECT

  public:
    explicit PtyBackend(QObject* parent = nullptr) : QObject(parent) {}
    ~PtyBackend() override = default;

    // Creates the backend for the current platform.
    static std::unique_ptr<PtyBackend> create();

    [[nodiscard]] virtual bool isRunning() const noexcept = 0;
    [[nodiscard]] QString shellPath() const { return shellPath_; }
    // The other machine the shell runs on, as the user knows it; empty for this computer. Paths
    // and processes of such a terminal are that machine's and mean nothing here.
    [[nodiscard]] virtual QString machineName() const { return {}; }
    // The running terminal's device, such as /dev/ttys012. Empty when none runs, and on Windows,
    // which has no such device.
    [[nodiscard]] virtual QString terminalDevice() const { return {}; }

    // What the next start() runs. Written for this computer: a backend of another machine
    // ignores it.
    void setLaunch(const TerminalLaunch& launch) { launch_ = launch; }

    // On failure returns false and fills `error` with a user-facing message.
    virtual bool start(const QString& workingDirectory, int rows, int columns, QString& error) = 0;
    virtual void write(const QByteArray& bytes) = 0;
    virtual void resize(int rows, int columns) = 0;
    // Ends the shell.
    virtual void stop() = 0;
    // The terminal goes away without the user closing it, as when a window closes or the app
    // quits. A backend whose shell can outlive that leaves it running.
    virtual void detach() { stop(); }

  signals:
    void outputReceived(const QByteArray& bytes);
    // Output from before the connection was made or came back, under the same contract. Programs
    // no longer wait for the parser's answers to it, so none may be sent. replayEnded() follows
    // before the next outputReceived.
    void replayReceived(const QByteArray& bytes, const faifocode::PtyReplay& replay);
    void replayEnded();
    void exited(int exitCode);
    // A start that finishes later has finished.
    void started();
    // The start failed, or a running terminal is gone and has no exit code to tell. `message` is
    // for the user.
    void failed(const QString& message);
    void connectionLost();
    void connectionRestored();
    // Something the user should know while the terminal goes on.
    void messageRequested(const QString& message);

  protected:
    QString shellPath_;
    TerminalLaunch launch_;
};

} // namespace faifocode
