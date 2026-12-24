#pragma once

#include "terminal/HostShell.h"
#include "terminal/TerminalHistory.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>
#include <memory>
#include <optional>

class QSocketNotifier;

namespace faifocode::daemon::terminal {

struct TerminalLimits final {
    int sessions{16};
    // At least sessionUnacknowledged and one read (8 KiB): less, and a read can drop output that a
    // client keeping up has not been sent yet.
    qsizetype historyBytes{1024 * 1024};
    qsizetype eventBytes{48 * 1024};
    qint64 sessionUnacknowledged{256 * 1024};
    qint64 connectionUnacknowledged{512 * 1024};
    qsizetype inputRequestBytes{64 * 1024};
    qsizetype pendingInputBytes{256 * 1024};
    // Read from all terminals together in one tick.
    qsizetype tickBytes{128 * 1024};
    int tickMs{10};
    int stallMs{10'000};
    int hangUpGraceMs{2'000};
    qint64 detachedMs{24LL * 60 * 60 * 1'000};
    int sweepMs{5 * 60 * 1'000};
};

// One terminal of a machine window: its shell, the newest output, and at most one attached
// connection (docs/decisions/2026-12-22-linux-machine-terminal.md). TerminalHost checks and
// answers the requests; this sends the events.
class TerminalSession final : public QObject {
    Q_OBJECT

  public:
    enum class State { Running, Ending, Exited };
    // How a client names itself when it attaches. It counts its attempts, so that one that was
    // held up on a dead connection does not replace a later one.
    struct Client final {
        QString id;
        qint64 attempt{0};
    };
    // What a session shares with the others.
    struct Ports final {
        std::function<void(quint64 connection, const QString& type, const QJsonObject&)> send;
        // How many more bytes the connection may have unacknowledged now.
        std::function<qint64(quint64 connection)> room;
        // Takes up to `wanted` bytes from this tick's reading budget.
        std::function<qsizetype(qsizetype wanted)> takeBudget;
        // Lets the terminals of the connection send in turn, this one among them.
        std::function<void(quint64 connection)> share;
        // Asks for tick() at the end of the current tick.
        std::function<void()> requestTick;
    };

    TerminalSession(std::unique_ptr<HostShell> shell, QString directory, Grid grid,
                    const TerminalLimits& limits, Ports ports, QObject* parent);
    ~TerminalSession() override;

    [[nodiscard]] QString id() const { return id_; }
    [[nodiscard]] State state() const noexcept { return state_; }
    [[nodiscard]] QString attachment() const { return attachment_; }
    [[nodiscard]] const Client& client() const noexcept { return client_; }
    [[nodiscard]] quint64 connection() const noexcept { return connection_; }
    [[nodiscard]] qint64 unacknowledged() const noexcept { return sent_ - acknowledged_; }
    [[nodiscard]] qint64 inputOffset() const noexcept { return inputOffset_; }
    [[nodiscard]] const QDateTime& startedAt() const noexcept { return startedAt_; }
    [[nodiscard]] HostShell* shell() const { return shell_.get(); }
    [[nodiscard]] QJsonObject describe() const;

    // Attaches, replacing the previous attachment, and returns what the client needs to
    // continue. Events start only after the caller has answered.
    QJsonObject attach(quint64 connection, std::optional<qint64> offset, std::optional<Grid> grid,
                       Client client);
    // Tells the attached client why, unless it asked for this itself.
    void detach(const QString& reason = {});
    // False when the offset was never sent. The room must be shared again afterwards.
    bool acknowledge(qint64 offset);
    void setGrid(Grid grid);
    enum class Input { Accepted, Gap, Full };
    Input write(qint64 offset, const QByteArray& bytes);
    // Ends the shell and what runs in its session; ended() follows.
    void end();

    // Reading and sending may go on; the room must be shared afterwards.
    void beginTick();
    // Takes one turn: sends at most one piece of output, and says whether it did.
    bool sendNext();
    // Whether nobody has been attached, and no program running, for the whole limit.
    [[nodiscard]] bool expired();

  signals:
    void ended();

  private:
    void pump();
    bool sendWaiting();
    void readTerminal();
    void updateReading();
    [[nodiscard]] bool clientIsBehind() const;
    void followPaste(const QByteArray& bytes);
    void writeTerminal();
    void sendOutput(qint64 allowed);
    void beginReplay();
    void repaint();
    void shellMayHaveExited();
    void beginEnding();
    void continueEnding();
    void finish();

    QString id_;
    std::unique_ptr<HostShell> shell_;
    QString directory_;
    QString shellPath_;
    Grid grid_;
    TerminalLimits limits_;
    Ports ports_;
    TerminalHistory history_;
    QDateTime startedAt_;
    State state_{State::Running};
    ShellExit exit_;

    QSocketNotifier* readable_{nullptr};
    QSocketNotifier* writable_{nullptr};
    QSocketNotifier* exited_{nullptr};
    QTimer exitPoll_;
    QTimer stall_;
    QTimer ending_;
    QElapsedTimer endingFor_;
    QElapsedTimer unusedFor_;

    QString attachment_;
    Client client_;
    quint64 connection_{0};
    qint64 sent_{0};
    qint64 acknowledged_{0};
    qint64 liveOffset_{0};
    bool replay_{false};       // The next event resets the client's parser.
    bool ready_{false};        // The attach request has been answered.
    bool sentThisTick_{false}; // More output waits for the tick, to be sent together.
    bool exitSent_{false};
    bool budgetSpent_{false};
    bool hungUp_{false}; // Nobody holds the terminal's other end now.
    bool stalled_{false};

    QByteArray input_;
    qint64 inputOffset_{0};
    QByteArray pasteTail_; // The end of the input, where a marker may have begun.
    bool pasteOpen_{false};
};

} // namespace faifocode::daemon::terminal
