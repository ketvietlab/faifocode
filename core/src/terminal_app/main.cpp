#include "terminal_app/SecureKeyboardEntry.h"
#include "terminal_app/TerminalAppearance.h"
#include "terminal_app/TerminalApplication.h"
#include "terminal_app/groups/TerminalWindows.h"
#include "terminal_app/groups/WindowGroupStore.h"
#include "ui/BundledFonts.h"

#include "FaifoProfile.h"
#include "FaifoStyle.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QIcon>

#include <memory>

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
    faifocode::TerminalApplication app(argc, argv);
    // The application name also names the settings domain, so it stays ASCII; users see the
    // display name (ADR 0029).
    QCoreApplication::setApplicationName(QStringLiteral("FaifoTerm"));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("FaifoTerm"));
    QCoreApplication::setApplicationVersion(QStringLiteral(FAIFOCODE_CM_VERSION));
    QCoreApplication::setOrganizationName(QStringLiteral("Ketsuite"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/brand/faifoterm-icon.png")));

    // The kit draws the window: the KÉT fonts (its font-sans and the profile's monospace), the
    // FaifoCode metrics, the saved appearance, then the style.
    faifocode::registerBundledFonts();
    faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    faifocode::restoreTerminalAppearance();
    faifo::Style::install(app);

    std::unique_ptr<faifocode::SecureKeyboardEntry> secureEntry;
    if (auto system = faifocode::SecureEventInput::forThisSystem()) {
        secureEntry = std::make_unique<faifocode::SecureKeyboardEntry>(*std::move(system));
        faifocode::followTerminalWindows(*secureEntry);
    }

    faifocode::WindowGroupStore groups;
    faifocode::TerminalWindows windows(groups, secureEntry.get());
    const auto openPath = [&windows](const QString& path) {
        const LaunchTarget target = targetForPath(path);
        windows.open(target.workingDirectory, target.commandPath);
    };
    app.setOpenPathHandler(openPath);

    const QStringList arguments = QCoreApplication::arguments();
    for (qsizetype index = 1; index < arguments.size(); ++index) {
        const QFileInfo info(arguments.at(index));
        if (info.exists()) {
            openPath(info.absoluteFilePath());
        }
    }
    // Opened with a file or folder, the app shows only that.
    if (windows.windows().isEmpty() && !windows.openStartupGroup()) {
        windows.open(); // The default profile, in the folder it names.
    }

    return QApplication::exec();
}
