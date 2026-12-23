#pragma once

#include "terminal/PtyBackend.h"

#include <QByteArray>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>

#include <memory>

namespace faifocode::remote {

class DaemonClient;

// A terminal of another machine, whose daemon runs the shell (pty/1,
// docs/decisions/2026-12-22-linux-machine-terminal.md). It never starts a process here.
//
// The shell outlives the connection. When the connection is back, the terminal gets the output it
// missed, or all that is kept when some of it is gone. Input that the daemon had not taken by then
// is dropped: an Enter must not run a command a minute later.
class DaemonPtyBackend final : public PtyBackend {
    Q_OBJECT

  public:
    // With a `terminalId`, the first start() attaches to that terminal instead of opening one.
    DaemonPtyBackend(DaemonClient* daemon, QString machineName, QString terminalId = {});
    ~DaemonPtyBackend() override;

    // Why the machine cannot run a terminal now; empty when it can.
    [[nodiscard]] static QString unavailableReason(const DaemonClient* daemon,
                                                   const QString& machineName);

    [[nodiscard]] bool isRunning() const noexcept override;
    [[nodiscard]] QString machineName() const override { return machineName_; }
    // The terminal shown now, empty while there is none.
    [[nodiscard]] QString terminalId() const { return terminalId_; }

    // Always accepted; failed() says later why it could not be opened.
    bool start(const QString& workingDirectory, int rows, int columns, QString& error) override;
    void write(const QByteArray& bytes) override;
    void resize(int rows, int columns) override;
    void stop() override;
    void detach() override;

  private:
    enum class State { Idle, Opening, Running, Reconnecting };
    // What becomes of a terminal whose opening is answered after its tab went away.
    enum class Unclaimed { Keep, Detach, Close };
    struct Grid final {
        int rows{24};
        int columns{80};
        bool operator==(const Grid&) const = default;
    };

    void request(bool fromStart);
    void answered(const QJsonObject& result, const QString& error);
    void attached(const QJsonObject& result);
    void end(const QString& reason);
    void leave();
    void connectionChanged(bool ready);
    void receive(const QString& type, const QJsonObject& payload);
    void receiveOutput(const QJsonObject& payload);
    void acknowledge();
    void sendInput();
    void inputAnswered(const QJsonObject& result, const QString& error, quint64 round);
    void sendGrid();
    // For pty.close: the daemon refuses it when the terminal is another client's by then.
    [[nodiscard]] QJsonObject claim() const;
    [[nodiscard]] QJsonObject addressed(QJsonObject payload = {}) const;

    QPointer<DaemonClient> daemon_;
    QString machineName_;
    QString terminalId_;
    QString attachmentId_;
    // The last one the daemon told us, while an attach request has not been answered.
    QString previousAttachmentId_;
    // Name this terminal's attach requests, so that the daemon knows it again when it took one
    // whose answer was lost.
    const QString clientId_;
    qint64 attempt_{0};
    QString directory_;
    State state_{State::Idle};
    std::shared_ptr<Unclaimed> unclaimed_; // Of the open or attach request on its way.
    Grid grid_;
    Grid sentGrid_;

    qint64 consumed_{0}; // The offset of the next byte of output.
    qint64 acknowledged_{0};
    qint64 liveOffset_{0};
    bool replaying_{false}; // Also while the first old byte is still to come.
    QTimer acknowledgement_;

    QByteArray input_;      // Not taken by the daemon yet.
    qint64 inputOffset_{0}; // Of its first byte.
    qsizetype inputSent_{0};
    quint64 inputRound_{0}; // Answers of an earlier round are about bytes sent again since.
    QTimer inputRetry_;
};

} // namespace faifocode::remote
