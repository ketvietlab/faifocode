#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <functional>

namespace faifocode::remote::ssh {
class SshMachineBackend;
} // namespace faifocode::remote::ssh

namespace faifocode {

class DesktopWindow;
class LinuxMachines;
class MainWindow;
class RelayMachines;
class RepositoryRouter;

// The app's one registry of which window has which machine (specs/003, ADR 2026-12-30). Every
// window lists every Linux machine reached over SSH in its sidebar; each is open in exactly one
// of them. Its workbench is built behind the one in front once the machine connects, one at a
// time and never during a press or a drag, and it goes before its backend does. A machine reached
// through the Relay has a section in every window and no workbench: its conversations open in
// this computer's.
class MachineWindows final : public QObject {
    Q_OBJECT

  public:
    using Factory = std::function<DesktopWindow*()>;

    MachineWindows(LinuxMachines& machines, Factory create, QObject* parent = nullptr);

    // Registers a window: it lists the machines from now on.
    void adopt(DesktopWindow* window);
    // Brings the machine's workbench, and its window, to the front; false while it has none and
    // is not connected.
    bool openMachine(const QString& machineId);
    // Brings this computer's workbench of the window used last to the front (of a new window
    // when none is open) and picks `machineId` there unless it is this computer.
    MainWindow* showThisMac(const QString& machineId = QStringLiteral("local"));
    // Brings forward the window whose folder on this computer is exactly `path`.
    bool raiseFolder(const QString& path);
    // A workbench the router raises for a request comes in front of its window's machines.
    void follow(RepositoryRouter& repositories);
    // What a later launch of the app asks for (Linux), on this computer: each folder as
    // itself and each file in the window used last; without a path, that window comes forward.
    void openLaunched(const QStringList& paths, RepositoryRouter& repositories);
    // Raises the window used last, whichever machine it shows.
    void raiseLastUsed();
    // The machine's workbench, in whichever window holds it.
    [[nodiscard]] MainWindow* machineWindow(const QString& machineId) const;

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    struct Machine {
        // Stays the same while the machine's id changes.
        QPointer<remote::ssh::SshMachineBackend> backend;
        QString id;
        // The SSH target; what its conversations are saved under.
        QString storageKey;
        QString name;
        QDateTime since;
        QPointer<DesktopWindow> holder;
        QPointer<MainWindow> workbench;
    };

    void schedule();
    void run();
    // Reads the machines as they are now, and gives every window its sections.
    void follow();
    void publish();
    void publish(DesktopWindow& window);
    Machine* find(const QString& machineId);
    [[nodiscard]] bool viaRelay(const QString& machineId) const;
    // The Relay machines' rows, in one window or all of them.
    void publishRelayRows(DesktopWindow& window);
    void publishRelayRows();
    void build(Machine& machine, DesktopWindow& window);
    void release(DesktopWindow* window);
    // Removal is asked of the workbench first: false keeps the machine.
    bool settleRemoval(const QString& machineId);
    void route(MainWindow* workbench);
    [[nodiscard]] QList<DesktopWindow*> windows() const;

    LinuxMachines& machines_;
    RelayMachines* relay_;
    Factory create_;
    QList<Machine> list_;
    // The window used last first.
    QList<QPointer<DesktopWindow>> windows_;
    QTimer timer_;
};

} // namespace faifocode
