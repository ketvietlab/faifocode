#include "terminal/DaemonPtyBackend.h"

#include "DaemonClient.h"
#include "terminal/ShellIntegration.h"

#include <QUuid>

#include <algorithm>
#include <utility>

namespace faifocode::remote {
namespace {

// The daemon sends at most 256 KiB that is not acknowledged. Answering for every key's echo would
// double the traffic, so small output is acknowledged together.
constexpr qint64 acknowledgeAtOnceBytes = 64 * 1024;
constexpr int acknowledgeLaterMs = 50;
// The daemon takes 64 KiB in one request and holds 256 KiB for a program that is not reading.
constexpr qsizetype inputPieceBytes = 48 * 1024;
constexpr qsizetype inputInFlightBytes = 192 * 1024;
constexpr qsizetype inputWaitingBytes = 8 * 1024 * 1024;
constexpr int inputRetryMs = 100;

QByteArray decoded(const QJsonValue& value) {
    return QByteArray::fromBase64(value.toString().toLatin1());
}

} // namespace

DaemonPtyBackend::DaemonPtyBackend(DaemonClient* daemon, QString machineName, QString terminalId)
    : daemon_(daemon), machineName_(std::move(machineName)), terminalId_(std::move(terminalId)),
      clientId_(QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    acknowledgement_.setSingleShot(true);
    acknowledgement_.setInterval(acknowledgeLaterMs);
    connect(&acknowledgement_, &QTimer::timeout, this, &DaemonPtyBackend::acknowledge);
    inputRetry_.setSingleShot(true);
    inputRetry_.setInterval(inputRetryMs);
    connect(&inputRetry_, &QTimer::timeout, this, &DaemonPtyBackend::sendInput);
    if (daemon == nullptr)
        return;
    connect(daemon, &DaemonClient::readyChanged, this, &DaemonPtyBackend::connectionChanged);
    connect(daemon, &DaemonClient::terminalEventReceived, this, &DaemonPtyBackend::receive);
    connect(daemon, &QObject::destroyed, this, [this] {
        if (state_ != State::Idle)
            end(tr("%1 is not connected.").arg(machineName_));
    });
}

DaemonPtyBackend::~DaemonPtyBackend() { DaemonPtyBackend::detach(); }

QString DaemonPtyBackend::unavailableReason(const DaemonClient* daemon,
                                            const QString& machineName) {
    if (daemon == nullptr || !daemon->isReady())
        return tr("%1 is not connected.").arg(machineName);
    // The first daemons with pty/1 end a shell for whoever asks, even while another window has it.
    if (!daemon->hasFeature(QStringLiteral("pty/1")) ||
        !daemon->hasFeature(QStringLiteral("pty.close_checked/1")))
        return tr("Update FaifoEngine on this machine.");
    return {};
}

bool DaemonPtyBackend::isRunning() const noexcept {
    return state_ == State::Running || state_ == State::Reconnecting;
}

bool DaemonPtyBackend::start(const QString& workingDirectory, const int rows, const int columns,
                             QString&) {
    directory_ = workingDirectory;
    resize(rows, columns);
    state_ = State::Opening;
    if (const QString reason = unavailableReason(daemon_, machineName_); !reason.isEmpty()) {
        // After start() has returned, like every other failure.
        unclaimed_ = std::make_shared<Unclaimed>(Unclaimed::Keep);
        QTimer::singleShot(0, this, [this, reason, asked = std::weak_ptr(unclaimed_)] {
            if (!asked.expired())
                end(reason);
        });
        return true;
    }
    request(true);
    return true;
}

// Opens a terminal, or attaches to the one with terminalId_.
void DaemonPtyBackend::request(const bool fromStart) {
    const bool opens = terminalId_.isEmpty();
    if (!attachmentId_.isEmpty())
        previousAttachmentId_ = std::exchange(attachmentId_, {});
    QJsonObject payload{{"rows", grid_.rows}, {"columns", grid_.columns}};
    if (opens) {
        payload.insert("path", directory_);
        // The user's own setting; the daemon has the scripts.
        payload.insert("shell_integration", shellIntegrationEnabled());
    } else {
        payload.insert("terminal_id", terminalId_);
        payload.insert("client_id", clientId_);
        payload.insert("attempt", ++attempt_);
        if (!fromStart) {
            if (consumed_ >= 0)
                payload.insert("offset", consumed_);
            payload.insert("previous_attachment_id", previousAttachmentId_);
        }
    }
    sentGrid_ = grid_;
    unclaimed_ = std::make_shared<Unclaimed>(Unclaimed::Keep);
    // The answer is needed even when the tab is gone by then: nobody else knows this shell.
    daemon_->call(
        opens ? QStringLiteral("pty.open") : QStringLiteral("pty.attach"), payload, {}, -1,
        [backend = QPointer<DaemonPtyBackend>(this), daemon = daemon_, unclaimed = unclaimed_,
         claimed = opens ? QJsonObject{} : claim()](const QJsonObject& result,
                                                    const QString& error) {
            if (*unclaimed == Unclaimed::Keep) {
                if (backend && backend->unclaimed_ == unclaimed)
                    backend->answered(result, error);
                return;
            }
            if (!daemon)
                return;
            if (!error.isEmpty()) {
                // Refused, the terminal is not ours to close. When only the answer was
                // lost, the daemon decides once it is back.
                if (*unclaimed == Unclaimed::Close && result.isEmpty() && !claimed.isEmpty())
                    daemon->call(QStringLiteral("pty.close"), claimed, {}, -1, {});
                return;
            }
            const QJsonObject address{{"terminal_id", result.value("terminal_id")},
                                      {"attachment_id", result.value("attachment_id")}};
            daemon->call(*unclaimed == Unclaimed::Close ? QStringLiteral("pty.close")
                                                        : QStringLiteral("pty.detach"),
                         address, {}, -1, {});
        });
}

void DaemonPtyBackend::answered(const QJsonObject& result, const QString& error) {
    unclaimed_.reset();
    if (error.isEmpty()) {
        attached(result);
        return;
    }
    if (result.isEmpty() && state_ == State::Reconnecting)
        return; // The connection was lost again; the next one asks again.
    if (result.isEmpty())
        end(tr("The connection to %1 was lost.").arg(machineName_));
    else if (result.value("error_code").toString() == QStringLiteral("not_found"))
        end(tr("This terminal has ended. It was closed, or FaifoEngine restarted on %1.")
                .arg(machineName_));
    else
        end(error);
}

void DaemonPtyBackend::attached(const QJsonObject& result) {
    const bool opened = terminalId_.isEmpty();
    const bool returned = state_ == State::Reconnecting;
    terminalId_ = result.value("terminal_id").toString();
    const QString attachment = result.value("attachment_id").toString();
    attachmentId_ = attachment;
    previousAttachmentId_.clear();
    shellPath_ = result.value("shell").toString();
    inputOffset_ = result.value("input_offset").toInteger();
    liveOffset_ = result.value("live_offset").toInteger();
    const bool wasReplaying = std::exchange(replaying_, true);
    // A replay from the start announces its own offset with its first event.
    if (!result.value("reset").toBool()) {
        consumed_ = acknowledged_ = result.value("offset").toInteger();
        replaying_ = consumed_ < liveOffset_;
    }
    state_ = State::Running;
    if (result.value("paste_open").toBool()) {
        // The connection was lost inside a paste. Until it is ended, the shell takes every key as
        // pasted text.
        write(QByteArrayLiteral("\x1b[201~"));
    }
    sendGrid();
    // Told before the terminal is said to run, with no bytes yet: the first ones can take a while,
    // and until they are read the prompt on the screen is an old one.
    if (replaying_)
        emit replayReceived({}, {});
    else if (wasReplaying)
        emit replayEnded();
    if (attachmentId_ != attachment)
        return;
    if (returned)
        emit connectionRestored();
    else
        emit started();
    if (opened && result.value("no_new_privileges").toBool())
        emit messageRequested(
            tr("sudo does not work in this terminal: the service that runs FaifoEngine on %1 "
               "does not allow it.")
                .arg(machineName_));
}

void DaemonPtyBackend::leave() {
    state_ = State::Idle;
    unclaimed_.reset();
    terminalId_.clear();
    attachmentId_.clear();
    previousAttachmentId_.clear();
    replaying_ = false;
    consumed_ = acknowledged_ = liveOffset_ = 0;
    acknowledgement_.stop();
    input_.clear();
    inputSent_ = 0;
    ++inputRound_;
    inputRetry_.stop();
}

void DaemonPtyBackend::end(const QString& reason) {
    leave();
    emit failed(reason);
}

void DaemonPtyBackend::stop() {
    // Until a request on its way is answered, the terminal may be another window's.
    if (unclaimed_)
        *unclaimed_ = Unclaimed::Close;
    else if (state_ != State::Idle && !terminalId_.isEmpty() && daemon_)
        daemon_->call(QStringLiteral("pty.close"), claim(), {}, -1, {});
    leave();
}

void DaemonPtyBackend::detach() {
    if (unclaimed_)
        *unclaimed_ = terminalId_.isEmpty() ? Unclaimed::Close : Unclaimed::Detach;
    if (state_ == State::Running && daemon_)
        daemon_->call(QStringLiteral("pty.detach"), addressed(), {}, -1, {});
    leave();
}

void DaemonPtyBackend::connectionChanged(const bool ready) {
    if (!ready) {
        if (state_ != State::Running)
            return;
        state_ = State::Reconnecting;
        acknowledgement_.stop();
        input_.clear();
        inputSent_ = 0;
        ++inputRound_;
        inputRetry_.stop();
        emit connectionLost();
        return;
    }
    if (state_ != State::Reconnecting)
        return;
    if (const QString reason = unavailableReason(daemon_, machineName_); !reason.isEmpty())
        end(reason);
    else
        request(false);
}

void DaemonPtyBackend::receive(const QString& type, const QJsonObject& payload) {
    if (state_ != State::Running || payload.value("attachment_id").toString() != attachmentId_)
        return;
    if (type == QStringLiteral("pty.output")) {
        receiveOutput(payload);
    } else if (type == QStringLiteral("pty.exited")) {
        // The same code a shell of this computer reports when a signal ended it.
        const int code =
            payload.value("signal").toInt() > 0 ? -1 : payload.value("exit_code").toInt();
        // Its output has been read, so the machine need not keep it.
        daemon_->call(QStringLiteral("pty.close"), claim(), {}, -1, {});
        leave();
        emit exited(code);
    } else if (type == QStringLiteral("pty.detached")) {
        end(payload.value("reason").toString() == QStringLiteral("taken_over")
                ? tr("This terminal is now open in another window.")
                : tr("This terminal was closed on %1.").arg(machineName_));
    }
}

void DaemonPtyBackend::receiveOutput(const QJsonObject& payload) {
    const QString attachment = attachmentId_;
    // A slot may close the terminal.
    const auto here = [this, &attachment] { return attachmentId_ == attachment; };
    const QByteArray bytes = decoded(payload.value("data"));
    const qint64 offset = payload.value("offset").toInteger();
    PtyReplay replay{false, payload.value("rows").toInt(), payload.value("columns").toInt()};
    if (payload.value("reset").toBool()) {
        consumed_ = acknowledged_ = offset;
        liveOffset_ = payload.value("live_offset").toInteger();
        replaying_ = true;
        replay.reset = true;
        emit replayReceived(decoded(payload.value("prologue")), replay);
        if (!here())
            return;
        replay.reset = false;
    } else if (offset != consumed_) {
        // Bytes are missing, which the protocol rules out. Start over instead of showing a
        // screen that is wrong.
        consumed_ = -1;
        state_ = State::Reconnecting;
        emit connectionLost();
        if (here() && daemon_ && daemon_->isReady())
            request(false);
        return;
    }
    const qsizetype old =
        replaying_ ? std::clamp<qint64>(liveOffset_ - consumed_, 0, bytes.size()) : 0;
    if (old > 0) {
        emit replayReceived(old == bytes.size() ? bytes : bytes.first(old), replay);
        if (!here())
            return;
    }
    if (replaying_ && consumed_ + old >= liveOffset_) {
        replaying_ = false;
        emit replayEnded();
        if (!here())
            return;
    }
    if (old < bytes.size()) {
        emit outputReceived(old == 0 ? bytes : bytes.sliced(old));
        if (!here())
            return;
    }
    // The parser has read the bytes: the signals are direct connections (PtyBackend).
    consumed_ += bytes.size();
    if (consumed_ - acknowledged_ >= acknowledgeAtOnceBytes)
        acknowledge();
    else if (consumed_ > acknowledged_ && !acknowledgement_.isActive())
        acknowledgement_.start();
}

void DaemonPtyBackend::acknowledge() {
    acknowledgement_.stop();
    if (state_ != State::Running || consumed_ == acknowledged_ || !daemon_)
        return;
    acknowledged_ = consumed_;
    daemon_->call(QStringLiteral("pty.ack"), addressed({{"offset", consumed_}}), {}, -1, {});
}

void DaemonPtyBackend::write(const QByteArray& bytes) {
    if (state_ != State::Running)
        return;
    if (input_.size() + bytes.size() > inputWaitingBytes) {
        // All or nothing: a paste with a hole in it would be worse.
        emit messageRequested(tr("The program is not reading its input. This was not sent."));
        return;
    }
    input_ += bytes;
    if (!inputRetry_.isActive())
        sendInput();
}

void DaemonPtyBackend::sendInput() {
    while (state_ == State::Running && daemon_ && inputSent_ < input_.size() &&
           inputSent_ < inputInFlightBytes) {
        const QByteArray piece = input_.mid(inputSent_, inputPieceBytes);
        const qint64 offset = inputOffset_ + inputSent_;
        inputSent_ += piece.size();
        daemon_->call(
            QStringLiteral("pty.write"),
            addressed({{"offset", offset}, {"data", QString::fromLatin1(piece.toBase64())}}), {},
            -1,
            [backend = QPointer<DaemonPtyBackend>(this),
             round = inputRound_](const QJsonObject& result, const QString& error) {
                if (backend)
                    backend->inputAnswered(result, error, round);
            });
    }
}

void DaemonPtyBackend::inputAnswered(const QJsonObject& result, const QString& error,
                                     const quint64 round) {
    if (round != inputRound_ || state_ != State::Running)
        return;
    const qint64 expected = result.value("input_offset").toInteger(-1);
    const qint64 taken = expected - inputOffset_;
    if (expected < 0 || taken < 0 || taken > input_.size()) {
        // The shell has exited, or the daemon counts another way: nothing here is sent again.
        input_.clear();
        inputSent_ = 0;
        ++inputRound_;
        if (expected >= 0)
            inputOffset_ = expected;
        return;
    }
    input_.remove(0, taken);
    inputOffset_ = expected;
    inputSent_ = std::max<qsizetype>(0, inputSent_ - taken);
    if (error.isEmpty()) {
        sendInput();
        return;
    }
    // The program is not reading. The pieces after this one were refused too, so all of them go
    // again, in order, once there may be room.
    ++inputRound_;
    inputSent_ = 0;
    inputRetry_.start();
}

void DaemonPtyBackend::resize(const int rows, const int columns) {
    grid_ = {std::clamp(rows, PtyGridLimits::minimum, PtyGridLimits::maximumRows),
             std::clamp(columns, PtyGridLimits::minimum, PtyGridLimits::maximumColumns)};
    sendGrid();
}

void DaemonPtyBackend::sendGrid() {
    if (state_ != State::Running || !daemon_ || grid_ == sentGrid_)
        return;
    sentGrid_ = grid_;
    daemon_->call(QStringLiteral("pty.resize"),
                  addressed({{"rows", grid_.rows}, {"columns", grid_.columns}}), {}, -1, {});
}

QJsonObject DaemonPtyBackend::claim() const {
    return {{"terminal_id", terminalId_},
            {"attachment_id", attachmentId_.isEmpty() ? previousAttachmentId_ : attachmentId_},
            {"client_id", clientId_}};
}

QJsonObject DaemonPtyBackend::addressed(QJsonObject payload) const {
    payload.insert("terminal_id", terminalId_);
    payload.insert("attachment_id", attachmentId_);
    return payload;
}

} // namespace faifocode::remote
