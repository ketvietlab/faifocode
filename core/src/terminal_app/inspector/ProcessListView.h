#pragma once

#include "terminal_app/inspector/TerminalProcesses.h"

#include <QListWidget>

namespace faifocode {

// The processes on a tab's terminal: name, foreground mark and pid, as kit navigation rows.
class ProcessListView final : public QListWidget {
    Q_OBJECT

  public:
    explicit ProcessListView(QWidget* parent = nullptr);
    // Does nothing when the list is the same. Keeps the selected process while it still runs, and
    // never moves the selection to another process that got its pid.
    void setProcesses(const QList<TerminalProcess>& processes);
    [[nodiscard]] const QList<TerminalProcess>& processes() const { return processes_; }
    // A default process, pid 0, when none is selected.
    [[nodiscard]] TerminalProcess selected() const;

  private:
    QList<TerminalProcess> processes_;
};

} // namespace faifocode
