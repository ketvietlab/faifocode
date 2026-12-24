#include "terminal/PtyProcess.h"

#include <utility>

namespace faifocode {

PtyProcess::PtyProcess(QObject* parent, std::unique_ptr<PtyBackend> backend)
    : QObject(parent), backend_(backend ? std::move(backend) : PtyBackend::create()) {
    PtyBackend* source = backend_.get();
    connect(source, &PtyBackend::outputReceived, this, &PtyProcess::outputReceived);
    connect(source, &PtyBackend::replayReceived, this, &PtyProcess::replayReceived);
    connect(source, &PtyBackend::replayEnded, this, &PtyProcess::replayEnded);
    connect(source, &PtyBackend::exited, this, [this](const int exitCode) {
        // The end of the previous session, told late, says nothing about the one being opened.
        if (!opening_)
            emit exited(exitCode);
    });
    connect(source, &PtyBackend::started, this, [this] {
        if (std::exchange(opening_, false))
            emit started();
    });
    connect(source, &PtyBackend::failed, this, [this](const QString& message) {
        opening_ = false;
        emit failed(message);
    });
    connect(source, &PtyBackend::connectionLost, this, &PtyProcess::connectionLost);
    connect(source, &PtyBackend::connectionRestored, this, &PtyProcess::connectionRestored);
    connect(source, &PtyBackend::messageRequested, this, &PtyProcess::messageRequested);
}

PtyProcess::~PtyProcess() { detach(); }

bool PtyProcess::isRunning() const noexcept { return backend_->isRunning(); }

QString PtyProcess::shellPath() const { return backend_->shellPath(); }

QString PtyProcess::machineName() const { return backend_->machineName(); }
QString PtyProcess::terminalDevice() const { return backend_->terminalDevice(); }

void PtyProcess::setLaunch(const TerminalLaunch& launch) { backend_->setLaunch(launch); }

bool PtyProcess::start(const QString& workingDirectory, const int rows, const int columns) {
    if (opening_ || isRunning()) {
        return true;
    }
    opening_ = true;
    QString error;
    if (!backend_->start(workingDirectory, rows, columns, error)) {
        opening_ = false;
        emit errorOccurred(error);
        return false;
    }
    // A backend that finished at once does not have to emit started() itself.
    if (backend_->isRunning() && std::exchange(opening_, false)) {
        emit started();
    } else if (opening_) {
        emit opening();
    }
    return true;
}

void PtyProcess::send(const QByteArray& bytes) {
    if (!isRunning() || bytes.isEmpty()) {
        return;
    }
    backend_->write(bytes);
}

void PtyProcess::resizeTerminal(const int rows, const int columns) {
    backend_->resize(rows, columns);
}

void PtyProcess::stop() {
    opening_ = false;
    backend_->stop();
}

void PtyProcess::detach() {
    opening_ = false;
    backend_->detach();
}

} // namespace faifocode
