#pragma once

#include "terminal/TerminalPanel.h"

#include <QJsonArray>
#include <QObject>
#include <QPointer>

#include <functional>

namespace faifocode {

namespace remote {
class DaemonClient;
}

// The terminals of a machine window (ADR 0144): where its tabs get their shells from, and the
// shells that kept running on the machine after their window closed. No shell is ever started on
// This Mac from here.
class MachineTerminals final : public QObject {
    Q_OBJECT

  public:
    using Done = std::function<void()>;

    // Dialogs open over `window`, which owns this.
    MachineTerminals(remote::DaemonClient* daemon, QString machineName, QWidget* window);

    // Why no terminal can be opened now; empty when one can.
    [[nodiscard]] QString unavailableReason() const;
    // For the tabs of a panel. With a `terminalId`, a tab shows that shell.
    [[nodiscard]] TerminalPanel::BackendFactory backends(const QString& terminalId = {}) const;

    // The window's first terminal: when shells were left running, asks which one to show.
    // False when there is nothing left to ask; otherwise `openNew` follows unless the user
    // chooses a shell or cancels.
    bool askFirst(Done openNew);
    // The same on request, saying so when there is none.
    void choose(Done openNew);

  signals:
    void chosen(const QString& directory, const QString& terminalId);
    void messageRequested(const QString& message);

  private:
    void list(std::function<void(const QJsonArray& left, const QString& error)> done);
    void showDialog(const QJsonArray& left, Done openNew);

    QPointer<remote::DaemonClient> daemon_;
    QString machineName_;
    QWidget* window_;
    bool asked_{false};
    bool listing_{false};
};

} // namespace faifocode
