#pragma once

#include "terminal_app/groups/TerminalWindowLayout.h"

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>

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
    // Opens the group's windows beside those that are open. False when there is no such group.
    bool openGroup(const QString& id);
    // The group chosen to open when the app starts, if there is one.
    bool openStartupGroup();

    // Those that are open, in the order they were opened.
    [[nodiscard]] QList<TerminalWindow*> windows() const;
    [[nodiscard]] TerminalArrangement arrangement() const;

  private:
    void add(TerminalWindow* window);
    void addMenu(TerminalWindow* window);

    WindowGroupStore& groups_;
    SecureKeyboardEntry* secureEntry_;
    QList<QPointer<TerminalWindow>> windows_;
};

} // namespace faifocode
