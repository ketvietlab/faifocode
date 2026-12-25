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

    [[nodiscard]] bool isRemote() const { return id != QStringLiteral("local"); }
};

} // namespace faifocode
