#include "core/LegacyAppData.h"
#include "core/LegacyEnvironment.h"
#include "terminal_app/TerminalApplication.h"
#include "terminal_app/TerminalWindow.h"
#include "ui/BundledFonts.h"

#include "FaifoProfile.h"
#include "FaifoStyle.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QIcon>
#include <QPointer>
#include <QVector>

#include <algorithm>
#include <functional>

#ifndef FAIFOCODE_CM_VERSION
#define FAIFOCODE_CM_VERSION "0.3.5"
#endif

namespace {

struct LaunchTarget final {
    QString workingDirectory;
    QString commandPath;
};

LaunchTarget targetForPath(const QString& path) {
    const QFileInfo info(path);
    if (info.isDir()) {
        return {info.absoluteFilePath(), {}};
    }
    if (info.isFile()) {
        return {info.absolutePath(), info.absoluteFilePath()};
    }
    return {QDir::homePath(), {}};
}

} // namespace

int main(int argc, char* argv[]) {
    faifocode::importLegacyEnvironment();
    faifocode::TerminalApplication app(argc, argv);
    // The application name also names the settings domain, so it stays ASCII; users see the
    // display name (ADR 0029). Before the rename it was "KetPlus Terminal" (ADR 0141).
    QCoreApplication::setApplicationName(QStringLiteral("FaifoTerm"));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("FaifoTerm"));
    QCoreApplication::setApplicationVersion(QStringLiteral(FAIFOCODE_CM_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("Ketsuite"));
    faifocode::importLegacyApplicationData(QStringLiteral("Ketsuite"),
                                           QStringLiteral("KetPlus Terminal"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/brand/ketplus-terminal-icon.png")));

    // The kit draws the window: the KÉT fonts (its font-sans and the profile's monospace), the
    // FaifoCode metrics, the saved appearance, then the style.
    faifocode::registerBundledFonts();
    faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    faifocode::restoreTerminalAppearance();
    faifo::Style::install(app);

    QVector<QPointer<faifocode::TerminalWindow>> windows;
    bool openedWindow = false;
    std::function<void(const LaunchTarget&)> openWindow;
    openWindow = [&app, &windows, &openedWindow, &openWindow](const LaunchTarget& target) {
        auto* window = new faifocode::TerminalWindow(target.workingDirectory, target.commandPath);
        openedWindow = true;
        windows.append(window);
        QObject::connect(window, &QObject::destroyed, &app, [&windows] {
            windows.erase(std::remove_if(windows.begin(), windows.end(),
                                         [](const auto& item) { return item.isNull(); }),
                          windows.end());
        });
        QObject::connect(
            window, &faifocode::TerminalWindow::newWindowRequested, &app,
            [&openWindow](const QString& workingDirectory) { openWindow({workingDirectory, {}}); });
        window->show();
        window->raise();
        window->activateWindow();
    };

    app.setOpenPathHandler([&openWindow](const QString& path) { openWindow(targetForPath(path)); });

    const QStringList arguments = QCoreApplication::arguments();
    for (qsizetype index = 1; index < arguments.size(); ++index) {
        const QFileInfo info(arguments.at(index));
        if (info.exists()) {
            openWindow(targetForPath(info.absoluteFilePath()));
        }
    }
    if (!openedWindow) {
        openWindow({QDir::homePath(), {}});
    }

    return QApplication::exec();
}
