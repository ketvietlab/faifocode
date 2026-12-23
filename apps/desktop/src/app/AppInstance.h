#pragma once

#include <QLocalServer>
#include <QObject>
#include <QStringList>

#include <functional>

class QLocalSocket;

namespace faifocode {

// What a second launch asks the running app to do.
struct LaunchRequest {
    // Absolute files and folders to open; empty raises the app.
    QStringList paths;
    // The launcher's permission to take the focus (xdg-activation), empty when it gave none.
    QString activationToken;
};

// One running app per profile and display on Linux, where each click on a launcher starts the
// executable again; macOS and Windows keep their own behaviour.
//
// The first process holds a file lock, which the kernel releases however the process ends, so
// one that was killed never blocks the next launch and never leaves two apps believing they
// are the first. The others hand their request to it over a socket only this user can open.
class AppInstance final : public QObject {
    Q_OBJECT

  public:
    enum class Role {
        Primary,   // This process is the app.
        Forwarded, // The running app took the request: exit.
        Unanswered // One is running but did not answer, or the lock is unusable: start anyway.
    };

    // `directory` is private to the user (the runtime directory); `key` separates profiles and
    // displays, see currentKey().
    AppInstance(QString directory, const QString& key, QObject* parent = nullptr);
    ~AppInstance() override;

    [[nodiscard]] Role start(const LaunchRequest& request, int answerTimeoutMs = 10'000);
    // Called for every request of a later launch, from the event loop. Requests that arrive
    // before the handler is set wait for it.
    void setHandler(std::function<void(const LaunchRequest&)> handler);

    // Settings and per-app data in use, and the display: a QA profile or a second desktop
    // session never raises a window somewhere else.
    [[nodiscard]] static QString currentKey();
    // Files and folders among command line arguments, as absolute paths.
    [[nodiscard]] static QStringList existingPaths(const QStringList& arguments);

  private:
    [[nodiscard]] bool forward(const LaunchRequest& request, int timeoutMs) const;
    void acceptRequests();
    void read(QLocalSocket* socket);

    QString lockPath_;
    QString socketPath_;
    int lock_{-1};
    QLocalServer server_;
    std::function<void(const LaunchRequest&)> handler_;
};

} // namespace faifocode
