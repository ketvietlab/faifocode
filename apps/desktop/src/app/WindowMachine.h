#pragma once

#include <QPointer>
#include <QString>

namespace faifocode::remote {
class DaemonClient;
} // namespace faifocode::remote

namespace faifocode {

// ADR 0144: the machine a window belongs to for its whole life. This Mac by default; a Linux
// machine reached over SSH is named by its machine id (the daemon host key fingerprint) and
// shown through that machine's daemon client, which the SSH backend owns and shares.
struct WindowMachine final {
    QString id{QStringLiteral("local")};
    // Shown in the window title, the sidebar and provider guides ("build-linux").
    QString name;
    QPointer<remote::DaemonClient> daemon;

    // What this machine's saved conversations and drafts are kept under. It stays when the id
    // changes (a verified host key); empty falls back to the id.
    QString storageKey;

    [[nodiscard]] bool isRemote() const { return id != QStringLiteral("local"); }
    // Empty for This Mac, which keeps the keys it always had.
    [[nodiscard]] QString storageScope() const {
        return !isRemote() ? QString{} : storageKey.isEmpty() ? id : storageKey;
    }
};

} // namespace faifocode
