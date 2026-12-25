#include "app/ApplicationAttributes.h"
#ifdef Q_OS_LINUX
#include "app/AppInstance.h"
#include "app/EmbeddedWindowInput.h"
#include "app/LinuxDisplay.h"
#include "app/LinuxFileDialogs.h"
#endif
#include "app/MachineWindows.h"
#include "app/MainWindow.h"
#include "app/QaSettingsIsolation.h"
#include "app/RepositoryRouter.h"
#include "cloud/OpenSslProvider.h"
#include "remote/LinuxMachines.h"
#include "ui/InterfaceFont.h"
#include "ui/Theme.h"
#include "update/AppUpdater.h"
#include "update/StoreUpdateHost.h"

#include "FaifoCodeProductVersion.h"
#include "ToolLocations.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QProcess>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QtWebView/QtWebView>

#include <cstdio>
#include <functional>
#include <optional>

int main(int argc, char* argv[]) {
    QElapsedTimer startupTimer;
    startupTimer.start();

    const auto organization = QStringLiteral("Ketsuite");
    const auto application = QStringLiteral("FaifoCode Pro");
    if (const auto error = faifocode::configureQaSettingsIsolation(organization, application);
        !error.isEmpty()) {
        std::fprintf(stderr, "FaifoCode QA settings isolation failed: %s\n", qPrintable(error));
        return 1;
    }

#ifdef Q_OS_MACOS
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Metal);
#endif
    // Started from the Finder or a desktop launcher, PATH lacks where a terminal finds the
    // provider CLIs (Homebrew, nvm and other Node version managers). The daemon it starts
    // inherits it.
    faifocode::tool_locations::addToolDirectoriesToPath();
    faifocode::control_crypto::keepDefaultProviderLoaded();
    QtWebView::initialize();
    faifocode::applyApplicationAttributes();
#ifdef Q_OS_LINUX
    // Read first: the first window this process shows would use the token up.
    const QString activationToken = qEnvironmentVariable("XDG_ACTIVATION_TOKEN");
    std::optional<faifocode::LinuxDisplay> display(std::in_place);
    std::optional<faifocode::LinuxFileDialogs> fileDialogs(std::in_place);
#endif
    QApplication app(argc, argv);
#ifdef Q_OS_LINUX
    fileDialogs.reset();
    display.reset();
    if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
        new faifocode::EmbeddedWindowInput(&app);
    // Installed-package diagnostic: inspect a real child, never the app's own
    // environment, and do not print unrelated variables (tokens, credentials).
    if (app.arguments().contains(QStringLiteral("--check-child-environment"))) {
        QProcess child;
        child.start(QStringLiteral("/usr/bin/env"), {QStringLiteral("-0")});
        if (!child.waitForFinished(5000) || child.exitStatus() != QProcess::NormalExit ||
            child.exitCode() != 0) {
            std::fprintf(stderr, "Child environment probe failed\n");
            return 1;
        }
        QJsonObject environment;
        for (const auto& entry : child.readAllStandardOutput().split('\0')) {
            const auto separator = entry.indexOf('=');
            if (separator < 0)
                continue;
            const auto name = entry.left(separator);
            if (name == "LD_LIBRARY_PATH" || name == "QT_PLUGIN_PATH" || name.startsWith("QML") ||
                name.startsWith("QTWEBENGINE")) {
                environment.insert(QString::fromUtf8(name),
                                   QString::fromUtf8(entry.mid(separator + 1)));
            }
        }
        std::puts(QJsonDocument(environment).toJson(QJsonDocument::Compact).constData());
        return 0;
    }
#endif
    // The names place settings and per-application data; users see the display name.
    QCoreApplication::setApplicationName(application);
    QGuiApplication::setApplicationDisplayName(QStringLiteral("FaifoCode"));
    QCoreApplication::setApplicationVersion(QStringLiteral(FAIFOCODE_PRODUCT_VERSION));
    QCoreApplication::setOrganizationName(organization);
    // Matches packaging/linux/faifocode-pro.desktop, so Wayland compositors use its name and icon.
    QGuiApplication::setDesktopFileName(QStringLiteral("faifocode-pro"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/brand/faifocode-app-icon.png")));
    // Benchmarks and captures against large fixtures: preferences and per-app data live in this
    // directory, so a run never reads or overwrites the installed app's windows, repositories or
    // conversation worktrees. Point FAIFOCODE_DAEMON_* at a separate daemon as well.
    if (const QString profile = qEnvironmentVariable("FAIFOCODE_PROFILE_DIR");
        !profile.isEmpty() && !qEnvironmentVariableIsSet("FAIFOCODE_QA_SETTINGS_DIR")) {
        QDir().mkpath(profile);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, profile);
        QCoreApplication::setApplicationName(QStringLiteral("FaifoCode-Profile-") +
                                             QString::number(qHash(QDir(profile).absolutePath())));
    }

#ifdef Q_OS_LINUX
    // Every click on a launcher starts the executable again: hand the request to the running app.
    std::optional<faifocode::AppInstance> instance;
    if (!qEnvironmentVariableIsSet("FAIFOCODE_BENCHMARK_STARTUP")) {
        using faifocode::AppInstance;
        instance.emplace(
            AppInstance::directory(
                QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation),
                QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)),
            AppInstance::currentKey());
        const auto role =
            instance->start({AppInstance::existingPaths(app.arguments().mid(1)), activationToken});
        if (role == AppInstance::Role::Forwarded)
            return 0;
        if (role == AppInstance::Role::NotResponding) {
            QMessageBox::warning(
                nullptr, QStringLiteral("FaifoCode is not responding"),
                QStringLiteral("FaifoCode is already running but does not respond. Wait for it, "
                               "or end its process, then open FaifoCode again."));
            return 1;
        }
    }
#endif

    faifocode::ThemeManager theme(app);
    faifocode::InterfaceUiFont::apply(app, theme.interfaceTextPixels());
    QObject::connect(&theme, &faifocode::ThemeManager::themeChanged, &app, [&app, &theme] {
        faifocode::InterfaceUiFont::apply(app, theme.interfaceTextPixels());
    });
    faifocode::RepositoryRouter repositories;
    // The app's one set of Linux machines (ADR 0119): every window shows it, and it connects
    // once, at launch, so each window's picker lists the machines before Connections opens.
    faifocode::LinuxMachines linuxMachines;
    linuxMachines.attachSshBackend();
    linuxMachines.attachRelayBackend();
    linuxMachines.start();
    std::function<faifocode::MainWindow*(const faifocode::WindowMachine&)> createMachineWindow;
    // ADR 0144: one window per Linux machine reached over SSH; This Mac windows as before.
    faifocode::MachineWindows machineWindows(
        linuxMachines, [&createMachineWindow](const faifocode::WindowMachine& machine) {
            return createMachineWindow(machine);
        });
    std::function<faifocode::MainWindow*()> createWindow;
    createMachineWindow = [&app, &theme, &repositories, &createWindow, &linuxMachines,
                           &machineWindows](const faifocode::WindowMachine& machine) {
        auto* window = new faifocode::MainWindow(theme, machine);
        window->setAttribute(Qt::WA_DeleteOnClose);
        // New Window opens This Mac, from any window.
        QObject::connect(window, &faifocode::MainWindow::newWindowRequested, &app,
                         [&createWindow] { createWindow()->show(); });
        window->useLinuxMachines(&linuxMachines);
        machineWindows.adopt(window);
        if (machine.isRemote())
            return window;
        QObject::connect(window, &faifocode::MainWindow::repositoryOpened, &repositories,
                         [&repositories, window](const QString& path) {
                             repositories.registerWindowLater(path, window);
                         });
        QObject::connect(window, &faifocode::MainWindow::repositoryRequested, &repositories,
                         &faifocode::RepositoryRouter::activate);
        QObject::connect(window, &faifocode::MainWindow::repositoryFileRequested, &repositories,
                         &faifocode::RepositoryRouter::openFile);
        QObject::connect(window, &faifocode::MainWindow::repositoryFileDiffRequested, &repositories,
                         &faifocode::RepositoryRouter::openFileDiff);
        return window;
    };
    createWindow = [&createMachineWindow] { return createMachineWindow({}); };
    QObject::connect(&repositories, &faifocode::RepositoryRouter::worktreeRequested, &app,
                     [](QWidget* window, const QString& path) {
                         if (auto* target = qobject_cast<faifocode::MainWindow*>(window))
                             target->switchToWorktree(path);
                     });
    QObject::connect(&repositories, &faifocode::RepositoryRouter::openRequested, &app,
                     [&createWindow](const QString& path) {
                         auto* target = createWindow();
                         target->openFolder(path);
                         target->show();
                         target->raise();
                         target->activateWindow();
                     });
    QObject::connect(&repositories, &faifocode::RepositoryRouter::fileRequested, &app,
                     [](QWidget* window, const QString& filePath) {
                         if (auto* target = qobject_cast<faifocode::MainWindow*>(window))
                             target->openFile(filePath);
                     });
    QObject::connect(&repositories, &faifocode::RepositoryRouter::fileDiffRequested, &app,
                     [](QWidget* window, const QString& filePath) {
                         if (auto* target = qobject_cast<faifocode::MainWindow*>(window))
                             target->openFileDiff(filePath);
                     });
    QObject::connect(&repositories, &faifocode::RepositoryRouter::openFileRequested, &app,
                     [&createWindow](const QString& repositoryPath, const QString& filePath) {
                         auto* target = createWindow();
                         target->openFolder(repositoryPath);
                         target->openFile(filePath);
                         target->show();
                         target->raise();
                         target->activateWindow();
                     });
    QObject::connect(&repositories, &faifocode::RepositoryRouter::openFileDiffRequested, &app,
                     [&createWindow](const QString& repositoryPath, const QString& filePath) {
                         auto* target = createWindow();
                         target->openFolder(repositoryPath);
                         target->openFileDiff(filePath);
                         target->show();
                         target->raise();
                         target->activateWindow();
                     });
    QObject::connect(&repositories, &faifocode::RepositoryRouter::activationFailed, &app,
                     [](const QString& message) {
                         QMessageBox::warning(QApplication::activeWindow(),
                                              QStringLiteral("FaifoCode Spotlight"), message);
                     });

    auto* window = createWindow();
    window->show();

    const auto arguments = QCoreApplication::arguments();
    bool openedArgument = false;
    for (qsizetype index = 1; index < arguments.size(); ++index) {
        const QFileInfo file(arguments.at(index));
        if (file.isFile()) {
            window->openFile(file.absoluteFilePath());
            openedArgument = true;
        } else if (file.isDir()) {
            window->openFolder(file.absoluteFilePath());
            openedArgument = true;
        }
    }
    if (!openedArgument) {
        window->restoreLastWorkspace();
    }
#ifdef Q_OS_LINUX
    if (instance) {
        instance->setHandler(
            [&machineWindows, &repositories](const faifocode::LaunchRequest& request) {
                // Qt's Wayland platform spends this on the next window that asks for the focus.
                if (!request.activationToken.isEmpty())
                    qputenv("XDG_ACTIVATION_TOKEN", request.activationToken.toUtf8());
                if (request.paths.isEmpty())
                    machineWindows.raiseLastUsed();
                for (const auto& path : request.paths) {
                    if (QFileInfo(path).isDir()) {
                        if (!machineWindows.raiseFolder(path))
                            repositories.openFolder(path);
                    } else if (auto* target = machineWindows.showThisMac()) {
                        target->openFile(path);
                    }
                }
            });
    }
#endif
    // Benchmarks of a large install open Agent Workspace, which lists every conversation, without
    // a keystroke that would take the focus from whatever the user is doing.
    if (qEnvironmentVariableIsSet("FAIFOCODE_BENCHMARK_AGENT_WORKSPACE")) {
        if (auto* action = window->findChild<QAction*>(QStringLiteral("agentWorkspaceAction")))
            action->setChecked(true);
    }
    // Scheduled update checks start once a window is up, so they never delay launch.
    QTimer::singleShot(0, &app, [] {
        faifocode::connectStoreUpdater();
        faifocode::AppUpdater::instance().start();
    });

    if (qEnvironmentVariableIsSet("FAIFOCODE_BENCHMARK_STARTUP")) {
        QTimer::singleShot(0, &app, [&app, &startupTimer] {
            const double elapsedMilliseconds =
                static_cast<double>(startupTimer.nsecsElapsed()) / 1'000'000.0;
            std::fprintf(stderr, "FAIFOCODE_STARTUP_MS=%.3f\n", elapsedMilliseconds);
            app.quit();
        });
    }

    return QApplication::exec();
}
