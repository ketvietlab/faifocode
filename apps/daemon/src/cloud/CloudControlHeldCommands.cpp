// Commands the relay delivered after a Microsoft Store update took hold of FaifoEngine (ADR
// 2026-12-08): answering them now would reject them, so they wait without an answer.
#include "cloud/CloudControlClient.h"

#include "runtime/SessionHost.h"

#include <QTimer>

#include <algorithm>
#include <utility>

namespace faifocode::daemon {

namespace {
// More than one poll answer and the paired peers can bring; the relay redelivers the rest.
constexpr int maximumHeldCommands = 256;
constexpr int heldCommandsCheckMs = 1'000;
} // namespace

void CloudControlClient::holdCommand(const QJsonObject& command, std::function<void()> run) {
    // A request from a paired device, as far as the update's quiet time is concerned.
    host_->noteRemoteRequest();
    const QString id = command.value(QStringLiteral("id")).toString();
    const auto same = std::find_if(heldCommands_.begin(), heldCommands_.end(),
                                   [&id](const HeldCommand& held) { return held.id == id; });
    HeldCommand held{id, [this, fence = accountFence(), run = std::move(run)] {
                         if (accountCurrent(fence))
                             run();
                     }};
    if (same != heldCommands_.end()) {
        // Delivered again with a newer claim: that is the one to answer.
        *same = std::move(held);
        return;
    }
    if (heldCommands_.size() >= maximumHeldCommands)
        return;
    heldCommands_.append(std::move(held));
    if (heldCommands_.size() == 1)
        QTimer::singleShot(heldCommandsCheckMs, this, &CloudControlClient::runHeldCommands);
}

// A successful update ends this process first: the relay then hands the unanswered commands to the
// new engine once their lease lapses.
void CloudControlClient::runHeldCommands() {
    if (heldCommands_.isEmpty())
        return;
    if (host_->heldForUpdate()) {
        QTimer::singleShot(heldCommandsCheckMs, this, &CloudControlClient::runHeldCommands);
        return;
    }
    for (const HeldCommand& held : std::exchange(heldCommands_, {}))
        held.run();
}

} // namespace faifocode::daemon
