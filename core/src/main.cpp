#include "app/FileOpenFilter.h"
#ifdef Q_OS_LINUX
#include "app/FreedesktopNotifier.h"
#endif
#include "app/MainWindow.h"
#include "app/ReviewCapture.h"
#include "ui/BundledFonts.h"
#include "ui/Theme.h"
#include <QSettings>
#include <QTemporaryDir>
#include <memory>

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QIcon>
#include <QTimer>

#include <cstdio>

#ifndef FAIFOCODE_CM_VERSION
#define FAIFOCODE_CM_VERSION "0.3.5"
#endif

int main(int argc, char* argv[]) {
    QElapsedTimer startupTimer;
    startupTimer.start();

    QApplication app(argc, argv);
    // The name places settings and per-application data; users see FaifoText.
    QCoreApplication::setApplicationName(QStringLiteral("FaifoCode Lite"));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("FaifoText"));
    QCoreApplication::setApplicationVersion(QStringLiteral(FAIFOCODE_CM_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("Ketsuite"));
    // Matches core/assets/linux/faifocode.desktop, so Wayland compositors use its name and icon.
    QGuiApplication::setDesktopFileName(QStringLiteral("faifocode"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/brand/faifocode-app-icon.png")));

    // Capture/benchmark runs use a clean temporary preference store and cannot
    // overwrite the installed application's session, theme or window state.
    std::unique_ptr<QTemporaryDir> captureSettings;
    if (qEnvironmentVariableIsSet("FAIFOCODE_CAPTURE") ||
        qEnvironmentVariableIsSet("FAIFOCODE_BENCHMARK_STARTUP")) {
        captureSettings = std::make_unique<QTemporaryDir>();
        if (!captureSettings->isValid())
            return 1;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, captureSettings->path());
        faifocode::prepareReviewCapture();
    }

    faifocode::registerBundledFonts();
    faifocode::ThemeManager theme(app);
#ifdef Q_OS_LINUX
    // Before the window, whose terminal and settings have command notices only with a notifier.
    faifocode::DesktopNotifier::setShared(new faifocode::FreedesktopNotifier(&app));
#endif
    faifocode::MainWindow window(theme);
    window.show();
    // Finder and the Dock open files with an event, also while FaifoText is running.
    faifocode::FileOpenFilter fileOpenFilter([&window](const QString& path) {
        const QFileInfo file(path);
        if (file.isDir())
            window.openFolder(file.absoluteFilePath());
        else if (file.isFile())
            window.openFile(file.absoluteFilePath());
        window.raise();
        window.activateWindow();
    });
    app.installEventFilter(&fileOpenFilter);

    const auto arguments = QCoreApplication::arguments();
    bool opened = false;
    for (qsizetype index = 1; index < arguments.size(); ++index) {
        const QFileInfo file(arguments.at(index));
        if (file.isFile()) {
            window.openFile(file.absoluteFilePath());
            opened = true;
        } else if (file.isDir()) {
            window.openFolder(file.absoluteFilePath());
            opened = true;
        }
    }
    // Started without a file or folder: continue where the last window closed. Files named
    // on the command line replace that session, but its unsaved changes still come back
    // rather than being lost when this window closes.
    if (!captureSettings)
        window.restoreSession(opened);

    // Review evidence without a screen: with QT_QPA_PLATFORM=offscreen, FAIFOCODE_CAPTURE=<file>
    // saves the window once it has laid out, then quits (docs/design-system.md).
    if (const QString capture = qEnvironmentVariable("FAIFOCODE_CAPTURE"); !capture.isEmpty())
        faifocode::runReviewCapture(theme, window, capture);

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
