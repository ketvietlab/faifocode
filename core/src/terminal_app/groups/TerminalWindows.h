#pragma once

#include "terminal_app/groups/TerminalWindowLayout.h"

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

namespace faifocode {

class SecureKeyboardEntry;
class TerminalWindow;
class WindowGroupStore;

// FaifoTerm's terminal windows. It opens them, one at a time or as a window group, gives each its
// Window menu and reads how they are arranged.
class TerminalWindows final : public QObject {
    Q_OBJECT

  public:
    // Both must outlive the windows. `secureEntry` is null where there is no secure input.
    TerminalWindows(WindowGroupStore& groups, SecureKeyboardEntry* secureEntry,
                    QObject* parent = nullptr);

    TerminalWindow* open(const QString& workingDirectory = {}, const QString& commandPath = {},
                         const QString& profileId = {});
    // Opens a window in the folder, or one that runs the file in the file's folder.
    void openPath(const QString& path);
    // Opens the group's windows beside those that are open. False when there is no such group.
    bool openGroup(const QString& id);
    // The same for any arrangement. `prepare` gets each window before its shells start.
    using Prepare = std::function<void(TerminalWindow* window, const TerminalWindowLayout& saved)>;
    void openArrangement(const TerminalArrangement& arrangement, const Prepare& prepare = {});
    // The app has started: opens the group chosen for that, or else a new window. Started to open
    // a file or folder, the app already has a window and shows only that.
    void openAtLaunch();

    // Those that are open, in the order they were opened.
    [[nodiscard]] QList<TerminalWindow*> windows() const;
    [[nodiscard]] TerminalArrangement arrangement() const;

  signals:
    // Also for each window of a group. It may not be visible yet.
    void opened(faifocode::TerminalWindow* window);

  private:
    void add(TerminalWindow* window);
    void addMenu(TerminalWindow* window);

    WindowGroupStore& groups_;
    SecureKeyboardEntry* secureEntry_;
    QList<QPointer<TerminalWindow>> windows_;
};

} // namespace faifocode
