#include "app/MachineSearch.h"

#include "DaemonClient.h"
#include <QUuid>

#include <utility>

namespace faifocode {

MachineSearch::MachineSearch(remote::DaemonClient* daemon, QString machineName, QObject* parent)
    : QObject(parent), daemon_(daemon), machineName_(std::move(machineName)) {
    if (daemon == nullptr)
        return;
    connect(daemon, &remote::DaemonClient::readyChanged, this, [this](const bool ready) {
        if (!ready && isRunning())
            finish({tr("%1 is not connected.").arg(machineName_)});
    });
}

bool MachineSearch::supportedBy(const remote::DaemonClient* daemon) {
    return daemon != nullptr && daemon->hasFeature(QStringLiteral("search/1"));
}

void MachineSearch::start(QJsonObject request, ItemsCallback onItems, FinishedCallback onFinished) {
    cancel();
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    id_ = id;
    onItems_ = std::move(onItems);
    onFinished_ = std::move(onFinished);
    if (!daemon_ || !daemon_->isReady()) {
        finish({tr("%1 is not connected.").arg(machineName_)});
        return;
    }
    request.insert(QStringLiteral("search_id"), id);
    daemon_->call(
        QStringLiteral("search.start"), request, {}, -1,
        [self = QPointer<MachineSearch>(this), id](const QJsonObject&, const QString& error) {
            if (!self || self->id_ != id)
                return;
            if (!error.isEmpty())
                self->finish({error});
            else
                self->askNext(id, 0);
        });
}

void MachineSearch::cancel() {
    if (!isRunning())
        return;
    const QString id = std::exchange(id_, {});
    onItems_ = {};
    onFinished_ = {};
    if (daemon_ && daemon_->isReady())
        daemon_->call(QStringLiteral("search.cancel"), {{"search_id", id}}, {}, -1,
                      [](const QJsonObject&, const QString&) {});
}

void MachineSearch::askNext(const QString& id, const qint64 cursor) {
    if (!daemon_) {
        finish({tr("%1 is not connected.").arg(machineName_)});
        return;
    }
    daemon_->call(
        QStringLiteral("search.next"), {{"search_id", id}, {"cursor", cursor}}, {}, -1,
        [self = QPointer<MachineSearch>(this), id](const QJsonObject& reply, const QString& error) {
            if (!self || self->id_ != id)
                return;
            if (!error.isEmpty()) {
                self->finish({error});
                return;
            }
            if (const auto items = reply.value("items").toArray(); !items.isEmpty()) {
                // The callback may start another search or close the window.
                const auto onItems = self->onItems_;
                onItems(items);
                if (!self || self->id_ != id)
                    return;
            }
            if (reply.value("done").toBool())
                self->finish(
                    {{}, reply.value("truncated").toBool(), reply.value("timed_out").toBool()});
            else
                self->askNext(id, reply.value("cursor").toInteger());
        });
}

void MachineSearch::finish(const Outcome& outcome) {
    id_.clear();
    onItems_ = {};
    if (const auto onFinished = std::exchange(onFinished_, {}))
        onFinished(outcome);
}

} // namespace faifocode
