#include "update/StoreUpdateHost.h"

#include "update/StoreAppUpdater.h"

#include "DaemonClient.h"
#include "app/MainWindow.h"

#include "StoreUpdates.h"

#include <QApplication>
#include <QJsonObject>
#include <QList>
#include <QWidget>

#include <algorithm>

namespace faifocode {
namespace {

QList<MainWindow*> mainWindows() {
    QList<MainWindow*> windows;
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (auto* window = qobject_cast<MainWindow*>(widget))
            windows.append(window);
    }
    return windows;
}

// The connection that holds the engine: it lives as long as the application, so the hold ends
// with it if the application dies.
remote::DaemonClient* engineClient() {
    static auto* client = new remote::DaemonClient(qApp);
    return client;
}

void ask(const QString& type, const QJsonObject& payload,
         std::function<void(bool, const QString&)> done) {
    engineClient()->call(type, payload, {}, -1,
                         [done = std::move(done)](const QJsonObject& result, const QString& error) {
                             const bool ok =
                                 error.isEmpty() && result.value(QStringLiteral("ok")).toBool();
                             QString reason = error;
                             if (!ok && reason.isEmpty())
                                 reason = result.value(QStringLiteral("error_message")).toString();
                             if (done)
                                 done(ok, ok ? QString{} : reason);
                         });
}

} // namespace

void connectStoreUpdater() {
    auto* updater = qobject_cast<StoreAppUpdater*>(&AppUpdater::instance());
    if (updater == nullptr)
        return;
    StoreUpdateHost host;
    host.holdEngine = [](const bool probe, std::function<void(bool, const QString&)> done) {
        ask(QStringLiteral("daemon.stop_for_update"), {{QStringLiteral("probe"), probe}},
            std::move(done));
    };
    host.finishEngine = [](std::function<void()> done) {
        // The application quits whatever the engine answers: the new version is in.
        ask(QStringLiteral("daemon.finish_update"), {},
            [done = std::move(done)](bool, const QString&) { done(); });
    };
    host.releaseEngine = [] { ask(QStringLiteral("daemon.release_update_hold"), {}, {}); };
    host.suspendEngineStart = [](const bool suspended) {
        remote::DaemonClient::setLaunchSuspended(suspended);
    };
    host.saveDocuments = [] {
        const auto windows = mainWindows();
        return std::all_of(windows.cbegin(), windows.cend(),
                           [](MainWindow* window) { return window->confirmDocumentsBeforeQuit(); });
    };
    host.setInstalling = [](const bool installing) {
        for (MainWindow* window : mainWindows()) {
            if (auto* content = window->centralWidget())
                content->setEnabled(!installing);
        }
    };
    host.window = []() -> quintptr {
        QWidget* window = QApplication::activeWindow();
        if (window == nullptr) {
            const auto windows = mainWindows();
            window = windows.isEmpty() ? nullptr : windows.first();
        }
        return window != nullptr ? static_cast<quintptr>(window->winId()) : 0;
    };
    host.otherInstances = [] { return store::otherProcessesOfThisProgram(); };
    host.reopenAfterUpdate = [](const bool reopen) { store::setReopenAfterUpdate(reopen); };
    host.openStore = [] { store::openStoreUpdatesPage(); };
    // Not quit(): that closes the windows, which would ask about the documents again.
    host.quit = [] { QCoreApplication::exit(0); };
    updater->setHost(std::move(host));
}

} // namespace faifocode
