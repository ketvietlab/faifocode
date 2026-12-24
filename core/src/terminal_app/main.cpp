#include "terminal_app/MacDesktopNotifier.h"
#include "terminal_app/SecureKeyboardEntry.h"
#include "terminal_app/TerminalAppearance.h"
#include "terminal_app/TerminalApplication.h"
#include "terminal_app/groups/TerminalWindows.h"
#include "terminal_app/groups/WindowGroupStore.h"
#include "terminal_app/resume/TerminalResume.h"
#include "terminal_app/scripting/ScriptingBridge.h"
#include "terminal_app/scripting/TerminalScripting.h"
#include "ui/BundledFonts.h"

#include "FaifoProfile.h"
#include "FaifoStyle.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QFontDatabase>
#include <QIcon>

#include <memory>

#ifndef FAIFOCODE_CM_VERSION
#define FAIFOCODE_CM_VERSION "0.3.5"
#endif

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
    faifocode::DesktopNotifier::setShared(faifocode::MacDesktopNotifier::create(&app));

    std::unique_ptr<faifocode::SecureKeyboardEntry> secureEntry;
    if (auto system = faifocode::SecureEventInput::forThisSystem()) {
        secureEntry = std::make_unique<faifocode::SecureKeyboardEntry>(*std::move(system));
        faifocode::followTerminalWindows(*secureEntry);
    }

    faifocode::WindowGroupStore groups;
    faifocode::TerminalWindows windows(groups, secureEntry.get());
    app.setOpenPathHandler([&windows](const QString& path) { windows.openPath(path); });
    faifocode::TerminalResume resume(windows);
    app.setLaunchedHandler([&resume] { resume.openAtLaunch(); });
    app.setQuitHandlers([&resume] { resume.saveBeforeQuit(); },
                        [&resume] { resume.quitCancelled(); });

    faifocode::TerminalScripting scripting(windows, groups, [&app] { app.finishLaunch(); });
    faifocode::setScriptingTarget(&scripting);

    const QStringList arguments = QCoreApplication::arguments();
    for (qsizetype index = 1; index < arguments.size(); ++index) {
        const QFileInfo info(arguments.at(index));
        if (info.exists()) {
            windows.openPath(info.absoluteFilePath());
        }
    }

    const int result = QApplication::exec();
    faifocode::setScriptingTarget(nullptr);
    return result;
}
