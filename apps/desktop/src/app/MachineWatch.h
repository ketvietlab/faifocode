#pragma once

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTimer>

namespace faifocode::remote {
class DaemonClient;
} // namespace faifocode::remote

namespace faifocode {

// ADR 0144: keeps the machine's daemon watching what one machine window shows, and says what to
// read again. The daemon watches for this window's connection only and forgets everything when
// it drops, so each new connection gets the whole set again, then one full read.
//
// Without fs.watch/1, or once the machine has no watches left, nothing is emitted and the window
// is refreshed by hand as before.
class MachineWatch final : public QObject {
    Q_OBJECT

  public:
    explicit MachineWatch(remote::DaemonClient* daemon, QObject* parent = nullptr);
    // Stops the watch: the connection belongs to the machine and outlives the window.
    ~MachineWatch() override;

    // How long a request the machine did not answer waits before it is sent again.
    static constexpr int retryMs = 5'000;

    // Whether the machine's daemon offers fs.watch (fs.watch/1 at daemon.hello).
    [[nodiscard]] static bool supportedBy(const remote::DaemonClient* daemon);

    void setDirectories(const QStringList& directories);
    void setFiles(const QStringList& files);
    // What the open Atlas bundles need besides those.
    void setAtlases(const QStringList& directories, const QStringList& files);
    // The checkout whose Git status the window shows.
    void setCheckout(const QString& path);

  signals:
    void directoryChanged(const QString& path);
    void fileChanged(const QString& path);
    void gitChanged();
    // The connection is back, or the daemon could not say what changed.
    void everythingChanged();
    // Changes are not reported any more, with the reason; said once per connection.
    void unavailable(const QString& reason);

  private:
    void send();
    void receive(const QString& type, const QJsonObject& payload);
    void reportUnavailable(const QString& reason);

    QPointer<remote::DaemonClient> daemon_;
    QStringList directories_;
    QStringList files_;
    QStringList atlasDirectories_;
    QStringList atlasFiles_;
    QString checkout_;
    // What this connection was last asked to watch.
    QJsonObject sent_;
    // The daemon may hold a watch for this connection, also when its reply was lost.
    bool held_{false};
    // The full read a new connection needs has not started; the next reply starts it.
    bool reread_{false};
    bool reported_{false};
    QTimer sendTimer_;
    QTimer retryTimer_;
};

} // namespace faifocode
