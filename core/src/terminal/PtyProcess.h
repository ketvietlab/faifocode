#pragma once

#include "terminal/PtyBackend.h"
#include "terminal/TerminalLaunch.h"

#include <QByteArray>
#include <QObject>
#include <QString>

#include <memory>

namespace faifocode {

class PtyProcess final : public QObject {
    Q_OBJECT

  public:
    // Without a backend, the platform's own.
    explicit PtyProcess(QObject* parent = nullptr, std::unique_ptr<PtyBackend> backend = {});
    // Detaches: a shell of this computer ends, one of another machine may go on.
    ~PtyProcess() override;

    [[nodiscard]] bool isRunning() const noexcept;
    // start() was accepted and neither started() nor failed() has come yet.
    [[nodiscard]] bool isOpening() const noexcept { return opening_; }
    [[nodiscard]] QString shellPath() const;
    [[nodiscard]] QString machineName() const;
    [[nodiscard]] QString terminalDevice() const;

    // What the next start() runs; a running shell is not affected.
    void setLaunch(const TerminalLaunch& launch);
    // True when the terminal runs or is opening.
    bool start(const QString& workingDirectory, int rows, int columns);
    // Dropped unless the terminal runs.
    void send(const QByteArray& bytes);
    void resizeTerminal(int rows, int columns);
    void stop();
    void detach();

  signals:
    void outputReceived(const QByteArray& bytes);
    void replayReceived(const QByteArray& bytes, const faifocode::PtyReplay& replay);
    void replayEnded();
    // The start was accepted and finishes later, with started() or failed().
    void opening();
    void started();
    void exited(int exitCode);
    void errorOccurred(const QString& message);
    // See PtyBackend.
    void failed(const QString& message);
    void connectionLost();
    void connectionRestored();
    void messageRequested(const QString& message);

  private:
    std::unique_ptr<PtyBackend> backend_;
    bool opening_{false};
};

} // namespace faifocode
