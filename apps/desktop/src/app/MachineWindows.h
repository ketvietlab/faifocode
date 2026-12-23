#pragma once

#include "app/WindowMachine.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>

#include <functional>

namespace faifocode {

class LinuxMachines;
class MainWindow;

// ADR 0144: the app's windows by machine. Each Linux machine reached over SSH has at most one
// window, opened from any window's picker and raised when picked again; This Mac has any
// number, and a machine window's other picks go to the This Mac window used last. A machine
// window closes when Connections stops listing the machine or its SSH route, before the
// backend that owns its daemon client is gone.
class MachineWindows final : public QObject {
    Q_OBJECT

  public:
    using Factory = std::function<MainWindow*(const WindowMachine& machine)>;

    MachineWindows(LinuxMachines& machines, Factory create, QObject* parent = nullptr);

    // Registers a window `create` made, so its picker routes here.
    void adopt(MainWindow* window);
    // Opens or raises the window of `machineId`; false when it has no SSH backend.
    bool openMachine(const QString& machineId);
    // Raises the This Mac window used last (a new one when none is open) and picks
    // `machineId` there unless it is This Mac.
    MainWindow* showThisMac(const QString& machineId = QStringLiteral("local"));
    // Raises the This Mac window that shows exactly `path`; false when none does.
    bool raiseFolder(const QString& path);
    // Raises the window used last, whichever machine it shows.
    void raiseLastUsed();
    [[nodiscard]] MainWindow* machineWindow(const QString& machineId) const {
        return windows_.value(machineId);
    }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void followMachines();

    LinuxMachines& machines_;
    Factory create_;
    QHash<QString, QPointer<MainWindow>> windows_;
    // This Mac windows, the one used last first.
    QList<QPointer<MainWindow>> thisMac_;
    QPointer<MainWindow> lastUsed_;
};

} // namespace faifocode
