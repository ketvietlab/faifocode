#include "terminal_app/scripting/TerminalScripting.h"

#include "terminal/PasteGuard.h"
#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal_app/TerminalWindow.h"
#include "terminal_app/groups/TerminalWindows.h"
#include "terminal_app/groups/WindowGroupStore.h"
#include "terminal_app/inspector/TerminalProcesses.h"
#include "terminal_app/panes/TerminalPaneArea.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QVariant>

#include <algorithm>
#include <utility>

namespace faifocode {
namespace {

// While FaifoTerm waits in one of the system's panels, such as Open Folder. Kit dialogs are part
// of their window and hold nothing up.
bool panelIsOpen(ScriptError& error) {
    if (QApplication::activeModalWidget() == nullptr)
        return false;
    error = {ScriptError::failed,
             QStringLiteral("FaifoTerm is waiting for an answer in an open panel.")};
    return true;
}

bool canRun(const QString& text, ScriptError& error) {
    // A shell may complete at a Tab, and so run something else than the script asked for.
    if (!text.contains(QLatin1Char('\t')) && paste_guard::withoutControlCharacters(text) == text)
        return true;
    error = {ScriptError::wrongParameter,
             QStringLiteral("The command has a tab or a control character. Nothing was typed.")};
    return false;
}

// The shell itself, at its prompt or in a loop of its own.
bool isShell(const QString& name, const QString& shellPath) {
    static const QStringList shells{
        QStringLiteral("sh"),   QStringLiteral("bash"), QStringLiteral("zsh"),
        QStringLiteral("fish"), QStringLiteral("dash"), QStringLiteral("ksh"),
        QStringLiteral("csh"),  QStringLiteral("tcsh"), QStringLiteral("pwsh"),
    };
    return shells.contains(name) || name == QFileInfo(shellPath).fileName();
}

QString textOfRows(const TerminalSession& session, const int first, const int count) {
    QStringList lines;
    lines.reserve(count);
    for (int row = first; row < first + count; ++row)
        lines.append(session.lineText(row));
    while (!lines.isEmpty() && lines.constLast().isEmpty()) // Below the last output.
        lines.removeLast();
    return lines.join(QLatin1Char('\n'));
}

} // namespace

TerminalScripting::TerminalScripting(TerminalWindows& windows, const WindowGroupStore& groups,
                                     std::function<void()> finishLaunch)
    : windows_(windows), groups_(groups), finishLaunch_(std::move(finishLaunch)) {}

QList<TerminalWindow*> TerminalScripting::windows() const { return windows_.windows(); }

QStringList TerminalScripting::profileNames() const {
    QStringList names;
    for (const TerminalProfile& profile : TerminalProfileStore::shared().profiles())
        names.append(profile.name);
    return names;
}

QStringList TerminalScripting::groupNames() const {
    QStringList names;
    for (const WindowGroup& group : groups_.groups())
        names.append(group.name);
    return names;
}

int TerminalScripting::idOf(QObject* object) {
    constexpr auto property = "faifoTermScriptId";
    static int next = QRandomGenerator::global()->bounded(1, 1'000'000) * 1000;
    const QVariant known = object->property(property);
    if (known.isValid())
        return known.toInt();
    object->setProperty(property, ++next);
    return next;
}

bool TerminalScripting::isBusy(const TerminalTab& pane) {
    const TerminalSession& session = pane.session();
    if (pane.isAboutToRun())
        return true;
    if (!session.isRunning())
        return false;
    // The marks also cover a loop the shell runs by itself. Shells without them are only asked
    // for the processes in front.
    if (session.commandIsRunning())
        return true;
    const auto processes = TerminalProcessSystem::instance().onTerminal(session.terminalDevice());
    return std::any_of(processes.begin(), processes.end(), [&](const TerminalProcess& process) {
        return process.foreground &&
               !(process.sessionLeader && isShell(process.name, session.shellPath()));
    });
}

QString TerminalScripting::profileOf(const TerminalTab& pane) {
    return TerminalProfileStore::shared().profile(pane.profileId()).name;
}

QString TerminalScripting::screenText(const TerminalSession& session) {
    return textOfRows(session, session.contentLineCount() - session.rows(), session.rows());
}

QString TerminalScripting::historyText(const TerminalSession& session) {
    return textOfRows(session, 0, session.contentLineCount());
}

std::optional<TerminalScripting::Place> TerminalScripting::placeFor(const Start& start,
                                                                    ScriptError& error) {
    Place place;
    if (start.profile) {
        const auto& profiles = TerminalProfileStore::shared().profiles();
        const auto named = [&](const Qt::CaseSensitivity sensitivity) {
            return std::find_if(profiles.begin(), profiles.end(), [&](const auto& profile) {
                return profile.name.compare(*start.profile, sensitivity) == 0;
            });
        };
        auto found = named(Qt::CaseSensitive);
        if (found == profiles.end())
            found = named(Qt::CaseInsensitive);
        if (found == profiles.end()) {
            error = {ScriptError::noSuchObject,
                     QStringLiteral("There is no profile named “%1”.").arg(*start.profile)};
            return std::nullopt;
        }
        place.profileId = found->id;
    }
    if (start.folder) {
        QString path = *start.folder;
        if (path == QLatin1String("~") || path.startsWith(QLatin1String("~/")))
            path.replace(0, 1, QDir::homePath());
        const QFileInfo folder(path);
        if (!folder.isAbsolute()) {
            error = {ScriptError::wrongParameter,
                     QStringLiteral("“%1” is not a full path to a folder.").arg(*start.folder)};
            return std::nullopt;
        }
        if (!folder.isDir() || !folder.isExecutable()) {
            error = {ScriptError::noSuchFolder,
                     QStringLiteral("The folder “%1” could not be opened.").arg(*start.folder)};
            return std::nullopt;
        }
        place.folder = QDir::cleanPath(path);
    }
    return place;
}

TerminalWindow* TerminalScripting::createWindow(const Start& start, ScriptError& error) const {
    if (panelIsOpen(error))
        return nullptr;
    const std::optional<Place> place = placeFor(start, error);
    return place ? windows_.open(place->folder, {}, place->profileId) : nullptr;
}

TerminalPaneArea* TerminalScripting::createTab(TerminalWindow& window, const Start& start,
                                               ScriptError& error) const {
    if (panelIsOpen(error))
        return nullptr;
    const std::optional<Place> place = placeFor(start, error);
    return place ? window.addTab(place->folder, {}, place->profileId) : nullptr;
}

bool TerminalScripting::run(const QString& text, TerminalTab& pane, ScriptError& error) const {
    if (!canRun(text, error))
        return false;
    if (pane.runText(text))
        return true;
    error = {ScriptError::failed, QStringLiteral("The shell in this tab has ended.")};
    return false;
}

TerminalWindow* TerminalScripting::run(const QString& text, ScriptError& error) const {
    if (!canRun(text, error))
        return nullptr;
    TerminalWindow* window = createWindow({}, error);
    if (window != nullptr && !text.isEmpty())
        window->currentTab()->runText(text); // It has just started.
    return window;
}

TerminalTab* TerminalScripting::split(TerminalPaneArea& tab, TerminalTab& pane,
                                      const Qt::Orientation orientation, ScriptError& error) const {
    if (panelIsOpen(error))
        return nullptr;
    // Only the tab in front follows the window's size, and a split is measured on the tab's.
    if (const QWidget* pages = tab.parentWidget(); pages != nullptr && !tab.isVisible())
        tab.resize(pages->contentsRect().size());
    TerminalTab* before = tab.focusedPane();
    tab.focusPane(&pane);
    TerminalTab* added = tab.split(orientation);
    if (added != nullptr)
        return added;
    tab.focusPane(before);
    error = {ScriptError::failed, QStringLiteral("There is no room for another pane.")};
    return nullptr;
}

bool TerminalScripting::openGroup(const QString& name, ScriptError& error) const {
    if (panelIsOpen(error))
        return false;
    const WindowGroup* group = groups_.groupNamed(name);
    if (group == nullptr) {
        error = {ScriptError::noSuchObject,
                 QStringLiteral("There is no window group named “%1”.").arg(name)};
        return false;
    }
    if (windows_.openGroup(group->id))
        return true;
    error = {ScriptError::failed,
             QStringLiteral("The window group “%1” has no windows.").arg(group->name)};
    return false;
}

bool TerminalScripting::mayClose(ScriptError& error) {
    if (panelIsOpen(error))
        return false;
    // An open menu belongs to what would be closed and still runs in it.
    if (QApplication::activePopupWidget() == nullptr)
        return true;
    error = {ScriptError::failed, QStringLiteral("A menu is open in FaifoTerm.")};
    return false;
}

} // namespace faifocode
