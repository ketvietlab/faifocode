#pragma once

#include <QString>

#include <functional>

class QWidget;
namespace faifo {
class Dialog;
}
namespace faifocode::remote {
class ControlV2Client;
}

namespace faifocode {

class LinuxMachineModel;

// "Connect a Linux machine" (#419 scope item 4): SSH (free) or the FaifoCode Relay (Pro).
//
// SSH takes a ~/.ssh/config alias or user@host[:port] and asks the model to connect. A host
// not in known_hosts comes back as a host key to accept or reject before anything is trusted.
// No mode has a password field: SSH authenticates with the user's keys or agent (ADR 0119).
//
// Until the model's backends are attached only the Relay mode is offered.
//
// The Relay mode pairs from a one-time ketplus:// link from faifoctl: pasting it claims the
// ticket, the Linux engine approves the claim by itself, and the card pins the host keys the
// link named. Signed in with the Pro entitlement, the card opens on it unless an SSH host is
// named; without the entitlement it explains that instead of pairing.
struct LinuxConnectHooks final {
    // The Relay needs a KetSuite account; called when the user asks to sign in.
    std::function<void()> signIn;
    // A Relay machine was trusted or an SSH machine connected.
    std::function<void(const QString& message)> finished;
};

enum class LinuxConnectMode { Ssh, Relay };

// Opens the card on `anchor`'s window; it deletes itself when it closes. With `sshHost` the SSH
// mode connects to that host at once (after a forgotten host key, to show the new one).
faifo::Dialog* openLinuxConnectDialog(QWidget* anchor, LinuxMachineModel* model,
                                      remote::ControlV2Client* client, LinuxConnectHooks hooks,
                                      LinuxConnectMode mode = LinuxConnectMode::Ssh,
                                      const QString& sshHost = {}, bool manageDaemon = false);

} // namespace faifocode
