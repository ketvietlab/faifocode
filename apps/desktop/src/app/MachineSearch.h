#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

namespace faifocode::remote {
class DaemonClient;
} // namespace faifocode::remote

namespace faifocode {

// ADR 0144 phase 3: one search at a time on a machine window's machine, through the search.*
// operations of its daemon. Answers to a search that was replaced or cancelled are dropped, and
// a lost connection ends the running one.
class MachineSearch final : public QObject {
    Q_OBJECT

  public:
    struct Outcome final {
        // Why the search ended early; empty when it ran to its end or to a limit.
        QString error;
        bool truncated{false};
        bool timedOut{false};
    };
    using ItemsCallback = std::function<void(const QJsonArray& items)>;
    using FinishedCallback = std::function<void(const Outcome& outcome)>;

    MachineSearch(remote::DaemonClient* daemon, QString machineName, QObject* parent = nullptr);

    // Whether the machine's daemon offers search.* (search/1 at daemon.hello).
    [[nodiscard]] static bool supportedBy(const remote::DaemonClient* daemon);

    // Starts the search `request` describes (search.start without its identifier) and drops the
    // previous one. `onFinished` runs once, unless the search is replaced or cancelled.
    void start(QJsonObject request, ItemsCallback onItems, FinishedCallback onFinished);
    void cancel();
    [[nodiscard]] bool isRunning() const { return !id_.isEmpty(); }

  private:
    void askNext(const QString& id, qint64 cursor);
    void finish(const Outcome& outcome);

    QPointer<remote::DaemonClient> daemon_;
    QString machineName_;
    QString id_;
    ItemsCallback onItems_;
    FinishedCallback onFinished_;
};

} // namespace faifocode
