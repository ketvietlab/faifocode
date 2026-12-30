#include "app/MainWindow.h"
#include "app/WorkbenchHost.h"

#include "DaemonClient.h"
#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoDialog.h"
#include "app/ConversationRepository.h"
#include "teams/TeamDirectory.h"
#include "teams/TeamMenus.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QLabel>
#include <QPointer>
#include <QScrollArea>
#include <QSettings>
#include <QStatusBar>

#include <utility>

namespace faifocode {
namespace {

constexpr auto feature = "workspace.repository_remove/1";
constexpr auto removedKey = "agentWorkspace/removedRepositories";

QStringList keptWorktrees(const QJsonObject& result) {
    QStringList kept;
    for (const auto value : result.value("keep_worktrees").toArray()) {
        const auto item = value.toObject();
        kept.append(item.value("path").toString() + QStringLiteral(" — ") +
                    item.value("reason").toString());
    }
    return kept;
}

void setDetails(faifo::Dialog* dialog, const QString& text, const QString& name) {
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMaximumHeight(qRound(faifo::Appearance::instance().scaled(250)));
    auto* details = new QLabel(text);
    details->setObjectName(name);
    details->setTextFormat(Qt::PlainText);
    details->setWordWrap(true);
    scroll->setWidget(details);
    dialog->setBody(scroll);
}

} // namespace

remote::DaemonClient* MainWindow::repositoryDaemon() {
    return machine_.isRemote() ? machine_.daemon.data() : accountDaemon();
}

// ADR 0144: a machine window removes repositories from the machine's list. This Mac's removed
// repositories and pins are keyed by path, so nothing here reads or writes them. Adding the
// repository again restores it.
void MainWindow::setupMachineRepositoryRemoval() {
    auto* daemon = machine_.daemon.data();
    if (daemon == nullptr)
        return;
    auto* list = sidebarList();
    const auto refresh = [list, daemon = QPointer(daemon)] {
        list->setRepositoryRemovalAvailable(daemon && daemon->isReady() &&
                                            daemon->hasFeature(feature));
    };
    connect(daemon, &remote::DaemonClient::readyChanged, list, refresh);
    connect(daemon, &remote::DaemonClient::noticeReceived, this,
            [this](const QString& type, const QJsonObject& payload) {
                if (type != "workspace.repository.changed")
                    return;
                // In memory until the machine's list, asked for on the same notice, replaces it.
                const auto path = QDir::cleanPath(payload.value("path").toString());
                sidebarRemovals_.repositories.remove(path);
                if (payload.value("removed").toBool())
                    removedSidebarRepositories_.insert(path);
                else
                    removedSidebarRepositories_.remove(path);
            });
    connect(list, &SidebarRepositoryList::repositoryRemovalRequested, this,
            [this](const QString& path) {
                bringToFront();
                afterMenuCloses(this, [this, path] { removeSidebarRepository(path); });
            });
    refresh();
}

void MainWindow::setupRepositoryRemoval() {
    if (machine_.isRemote()) {
        setupMachineRepositoryRemoval();
        return;
    }
    const auto cached = followJunctions(QSettings().value(removedKey).toStringList());
    removedSidebarRepositories_ = QSet<QString>(cached.cbegin(), cached.cend());
    auto* daemon = accountDaemon();
    auto* list = sidebarList();
    const QPointer<MainWindow> window(this);
    const auto refresh = [window, daemon, list] {
        const bool available = daemon->hasFeature(feature);
        list->setRepositoryRemovalAvailable(available);
        if (!available || !window)
            return;
        daemon->call("workspace.list", {}, {}, -1, [window](const auto& result, const auto& error) {
            if (!window || !error.isEmpty())
                return;
            QSet<QString> removed;
            for (const auto value : result.value("removed_repositories").toArray())
                removed.insert(followJunctions(value.toString()));
            window->removedSidebarRepositories_ = std::move(removed);
            QSettings().setValue(removedKey, window->removedSidebarRepositories_.values());
            window->scheduleSidebarRefresh();
        });
        const auto opened = std::exchange(window->explicitlyOpenedRepositories_, {});
        for (const auto& path : opened)
            window->restoreSidebarRepository(path);
    };
    connect(daemon, &remote::DaemonClient::readyChanged, list, refresh);
    connect(daemon, &remote::DaemonClient::noticeReceived, this,
            [this](const QString& type, const QJsonObject& payload) {
                if (type != "workspace.repository.changed")
                    return;
                const auto path = followJunctions(payload.value("path").toString());
                // The daemon's word replaces what this window expected.
                sidebarRemovals_.repositories.remove(path);
                if (payload.value("removed").toBool()) {
                    removedSidebarRepositories_.insert(path);
                    sidebarList()->setRepositoryPinned(path, false);
                } else {
                    removedSidebarRepositories_.remove(path);
                }
                QSettings().setValue(removedKey, removedSidebarRepositories_.values());
                scheduleSidebarRefresh(true);
            });
    connect(list, &SidebarRepositoryList::repositoryRemovalRequested, this,
            [this](const QString& path) {
                bringToFront();
                afterMenuCloses(this, [this, path] { removeSidebarRepository(path); });
            });
    refresh();
}

void MainWindow::restoreSidebarRepository(const QString& path) {
    if (machine_.isRemote())
        return;
    const auto repository = conversationRepositoryRoot(path);
    if (!isSidebarRepository(repository))
        return;
    auto* daemon = accountDaemon();
    if (!daemon->isReady()) {
        explicitlyOpenedRepositories_.insert(repository);
        return;
    }
    if (daemon->hasFeature(feature))
        daemon->call("workspace.repository.restore", {{"path", repository}}, {}, -1, {});
}

void MainWindow::setRepositoryRemovalPending(const QString& path, const bool pending) {
    if (pending)
        pendingRepositoryRemovals_.insert(path);
    else
        pendingRepositoryRemovals_.remove(path);
    sidebarList()->setRepositoryRemovalPending(path, pending);
}

void MainWindow::removeSidebarRepository(const QString& path) {
    auto* daemon = repositoryDaemon();
    if (daemon == nullptr || selectedMachineId_ != "local" || !daemon->hasFeature(feature) ||
        pendingRepositoryRemovals_.contains(path))
        return;
    setRepositoryRemovalPending(path, true);
    // Checking a repository with many worktrees takes a moment; others can be removed meanwhile.
    const QString name = QFileInfo(path).fileName();
    statusBar()->showMessage(tr("Checking what removing %1 deletes…").arg(name));
    const QPointer<MainWindow> window(this);
    // On a machine only its list changes: every worktree and file stays.
    const bool keepAll = machine_.isRemote();
    QJsonObject request{{"path", path}};
    if (keepAll)
        request.insert("keep_worktrees", true);
    daemon->call(
        "workspace.repository.preview", request, {}, -1,
        [window, path, name, request, keepAll](const QJsonObject& plan, const QString& error) {
            if (!window)
                return;
            window->statusBar()->clearMessage();
            if (!error.isEmpty() || window->selectedMachineId_ != "local") {
                window->setRepositoryRemovalPending(path, false);
                if (!error.isEmpty())
                    window->statusBar()->showMessage(error, 9000);
                return;
            }
            QStringList worktrees;
            for (const auto value : plan.value("remove_worktrees").toArray())
                worktrees.append(value.toString());
            // An older daemon ignores the request to keep them.
            if (keepAll && !worktrees.isEmpty()) {
                window->setRepositoryRemovalPending(path, false);
                window->statusBar()->showMessage(tr("Update FaifoEngine on this machine."), 9000);
                return;
            }
            // The daemon deletes the teams it places here when it answers; the user confirms the
            // ones on screen. A folder that came or went in between can swap one for another.
            const auto listed = window->sidebarList()->listedTeams(path);
            const auto named = plan.value("team_ids");
            QSet<QString> planned;
            for (const auto value : named.toArray())
                planned.insert(value.toString());
            // A daemon that has teams but does not name them also deletes the conversations members
            // of other teams have here, and may delete a worktree one of those teams works in. It
            // removes only a repository whose plan deletes nothing. The plan's fingerprint covers
            // conversations, teams and worktrees, so the daemon refuses it once there is any.
            auto* daemon = window->repositoryDaemon();
            const bool unnamed =
                !named.isArray() && (daemon == nullptr || daemon->hasFeature("teams/1"));
            const bool deletesNothing = plan.value("conversation_count").toInteger() == 0 &&
                                        plan.value("team_count").toInteger() == 0 &&
                                        worktrees.isEmpty();
            if ((unnamed && !deletesNothing) || planned != listed) {
                const QString updateEngine =
                    keepAll ? tr("this FaifoEngine does not say which teams that would delete. "
                                 "Update FaifoEngine on this machine.")
                            : tr("this FaifoEngine does not say which teams that would delete. "
                                 "Update FaifoEngine on this computer.");
                window->setRepositoryRemovalPending(path, false);
                window->statusBar()->showMessage(
                    tr("%1 was not removed: %2")
                        .arg(name, unnamed ? updateEngine
                                           : tr("the teams listed under it have changed. Check "
                                                "them and try again.")),
                    9000);
                // What the sidebar shows is out of date, and nothing else may announce it.
                if (window->teams_ != nullptr)
                    window->teams_->refresh();
                window->scheduleSidebarRefresh(true);
                return;
            }
            const auto kept = keptWorktrees(plan);
            const QString details =
                tr("%1\n\nThis removes %2 conversation(s) and %3 team(s) from your workspace.")
                    .arg(path)
                    .arg(plan.value("conversation_count").toInteger())
                    .arg(plan.value("team_count").toInteger()) +
                (keepAll ? tr("\n\nNo file is deleted on %1. Add the repository again to restore "
                              "it to the list.")
                               .arg(window->machine_.name)
                         : tr("\n\nWorktrees to delete\n%1")
                               .arg(worktrees.isEmpty() ? tr("None") : worktrees.join('\n'))) +
                tr("\n\nWorktrees to keep\n%1").arg(kept.isEmpty() ? tr("None") : kept.join('\n'));
            auto* dialog = new faifo::Dialog(tr("Remove repository from workspace?"),
                                             window->host_->dialogParent());
            dialog->setObjectName(QStringLiteral("repositoryRemovalDialog"));
            connect(dialog, &faifo::Dialog::finished, dialog, &QObject::deleteLater);
            dialog->setCardWidth(560);
            setDetails(dialog, details, QStringLiteral("repositoryRemovalDetails"));
            auto* cancel = dialog->addButton(tr("Cancel"));
            cancel->setObjectName(QStringLiteral("repositoryRemovalCancel"));
            connect(cancel, &QAbstractButton::clicked, dialog, &faifo::Dialog::reject);
            auto* remove = dialog->addButton(tr("Remove repository"), faifo::ButtonVariant::Danger);
            remove->setObjectName(QStringLiteral("repositoryRemovalConfirm"));
            connect(remove, &QAbstractButton::clicked, dialog, &faifo::Dialog::accept);
            connect(dialog, &faifo::Dialog::rejected, window,
                    [window, path] { window->setRepositoryRemovalPending(path, false); });
            const auto token = plan.value("plan").toString();
            connect(dialog, &faifo::Dialog::accepted, window,
                    [window, path, name, token, kept, request] {
                        // The client would keep the request and delete a machine's teams once it
                        // is back; while it is away they are read-only (ADR 0144).
                        if (window->refuseWhileMachineAway()) {
                            window->setRepositoryRemovalPending(path, false);
                            return;
                        }
                        auto* daemon = window->repositoryDaemon();
                        if (daemon == nullptr || !daemon->hasFeature(feature) ||
                            window->selectedMachineId_ != "local") {
                            window->setRepositoryRemovalPending(path, false);
                            window->statusBar()->showMessage(
                                window->machine_.isRemote()
                                    ? tr("%1 is not connected.").arg(window->machine_.name)
                                    : tr("Reconnect to FaifoEngine on this computer to remove the "
                                         "repository."),
                                9000);
                            return;
                        }
                        QJsonObject confirmed = request;
                        confirmed.insert("plan", token);
                        window->statusBar()->showMessage(tr("Removing %1…").arg(name));
                        // Gone from the sidebar at once; a refusal puts it back in its place.
                        // Without a connection to This Mac's engine the request waits, and so does
                        // the row.
                        if (daemon->isReady()) {
                            window->sidebarRemovals_.repositories.insert(path);
                            window->scheduleSidebarRefresh();
                        }
                        daemon->call(
                            "workspace.repository.remove", confirmed, {}, -1,
                            [window, path, name, kept](const auto& result, const auto& error) {
                                if (!window)
                                    return;
                                window->setRepositoryRemovalPending(path, false);
                                if (window->sidebarRemovals_.repositories.remove(path))
                                    window->scheduleSidebarRefresh();
                                if (!error.isEmpty()) {
                                    window->statusBar()->showMessage(
                                        tr("%1 was not removed: %2").arg(name, error), 9000);
                                    return;
                                }
                                if (window->machine_.isRemote())
                                    window->refreshMachineRepositories();
                                const auto retained = keptWorktrees(result);
                                const auto warning = result.value("warning").toString();
                                if (retained == kept && warning.isEmpty()) {
                                    window->statusBar()->showMessage(
                                        tr("%1 was removed from the workspace.").arg(name), 5000);
                                    return;
                                }
                                window->statusBar()->clearMessage();
                                window->ask([=] {
                                    auto* notice = new faifo::Dialog(
                                        tr("%1 was removed from the workspace").arg(name),
                                        window->host_->dialogParent());
                                    QObject::connect(notice, &faifo::Dialog::finished, notice,
                                                     &QObject::deleteLater);
                                    setDetails(notice,
                                               retained.join('\n') +
                                                   (warning.isEmpty() ? QString{} : '\n' + warning),
                                               QStringLiteral("repositoryRemovalResult"));
                                    auto* close = notice->addButton(tr("Close"));
                                    QObject::connect(close, &QAbstractButton::clicked, notice,
                                                     &faifo::Dialog::accept);
                                    notice->open();
                                });
                            });
                    });
            dialog->open();
            cancel->setFocus(Qt::PopupFocusReason);
        });
}

} // namespace faifocode
