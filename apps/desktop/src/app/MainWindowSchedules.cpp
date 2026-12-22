#include "app/MainWindow.h"

#include "DaemonClient.h"
#include "agent/AgentWorkspaceView.h"
#include "schedules/ComposerSchedule.h"
#include "schedules/ScheduleClient.h"
#include "schedules/ScheduleWindows.h"

#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>

namespace faifocode {

void MainWindow::setupSchedules() {
    schedules_ = new ScheduleWindows(this);
    schedulesAction_ = schedules_->createAction(this);
    for (QAction* bar : menuBar()->actions()) {
        QMenu* menu = bar->menu();
        if (menu == nullptr || menu->title() != QStringLiteral("&View"))
            continue;
        const QList<QAction*> actions = menu->actions();
        const int index = actions.indexOf(remoteControlAction_);
        QAction* before =
            index >= 0 && index + 1 < actions.size() ? actions.at(index + 1) : nullptr;
        if (before != nullptr)
            menu->insertAction(before, schedulesAction_);
        else
            menu->addAction(schedulesAction_);
        break;
    }

    // ADR 0144: a machine window's schedules are its machine's; This Mac's are never shown there.
    const QPointer<remote::DaemonClient> daemon(windowDaemon());
    auto* client = schedules_->client();
    client->setTransport([daemon](const QString& type, const QJsonObject& payload,
                                  ScheduleClient::Reply reply) {
        if (!daemon) {
            if (reply)
                reply({}, MainWindow::tr("The machine is not connected."));
            return;
        }
        daemon->call(type, payload, {}, -1,
                     [reply = std::move(reply)](const QJsonObject& result, const QString& error) {
                         if (reply)
                             reply(result, error);
                     });
    });
    const QString machine = machine_.isRemote() ? machine_.name : QString{};
    const auto update = [client, daemon, machine] {
        const bool ready = daemon && daemon->isReady();
        const bool supported = ready && daemon->hasFeature(QStringLiteral("schedules/1"));
        if (machine.isEmpty()) {
            client->setAvailable(supported);
            return;
        }
        if (ready)
            client->setMachine(machine, daemon->hostTimeZone());
        if (supported)
            client->setAvailable(true);
        else if (ready)
            client->setUnavailable(tr("Update FaifoEngine on this machine."), false);
        else
            client->setUnavailable(tr("%1 is not connected.").arg(machine), true);
    };
    client->setMachine(machine, {});
    if (daemon) {
        connect(daemon, &remote::DaemonClient::readyChanged, client, update);
        connect(daemon, &QObject::destroyed, client, update, Qt::QueuedConnection);
        connect(daemon, &remote::DaemonClient::scheduleEventReceived, client,
                &ScheduleClient::applyEvent);
    }
    connect(schedules_, &ScheduleWindows::conversationRequested, this, &MainWindow::openTeamMember);
    update();
    attachComposerSchedule();
}

void MainWindow::attachComposerSchedule() {
    if (schedules_ == nullptr || agentWorkspace_ == nullptr)
        return;
    if (composerSchedule_ == nullptr) {
        composerSchedule_ = new ComposerSchedule(this);
        composerSchedule_->setClient(schedules_->client());
        connect(composerSchedule_, &ComposerSchedule::openRequested, this,
                &MainWindow::showSchedules);
        connect(composerSchedule_, &ComposerSchedule::editRequested, this,
                &MainWindow::editSchedule);
    }
    agentWorkspace_->setScheduleBridge(composerSchedule_);
}

void MainWindow::showSchedules(const QString& scheduleId) {
    if (schedules_ != nullptr)
        schedules_->show(scheduleId);
}

void MainWindow::editSchedule(const QString& scheduleId) {
    if (schedules_ != nullptr)
        schedules_->edit(scheduleId);
}

} // namespace faifocode
