#pragma once

#include "terminal/TerminalLaunch.h"

#include <QByteArray>
#include <QObject>
#include <QString>

#include <memory>

namespace faifocode {

class PtyBackend;

class PtyProcess final : public QObject {
    Q_OBJECT

  public:
    explicit PtyProcess(QObject* parent = nullptr);
    ~PtyProcess() override;

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] QString shellPath() const;
    [[nodiscard]] QString terminalDevice() const;

    // What the next start() runs; a running shell is not affected.
    void setLaunch(const TerminalLaunch& launch);
    bool start(const QString& workingDirectory, int rows, int columns);
    void send(const QByteArray& bytes);
    void resizeTerminal(int rows, int columns);
    void stop();

  signals:
    void outputReceived(const QByteArray& bytes);
    void started();
    void exited(int exitCode);
    void errorOccurred(const QString& message);

  private:
    std::unique_ptr<PtyBackend> backend_;
};

} // namespace faifocode
