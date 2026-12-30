// A machine's heading over its repositories, as the mock's MachineHeader: not a level of the
// tree. It names the machine, says how it is reached and, when it is not connected, why and
// what to press.
#pragma once

#include "workspace/SidebarSection.h"

#include <QWidget>

class QAbstractButton;
class QLabel;
class QMenu;
namespace faifo {
class Badge;
class Button;
class IconButton;
} // namespace faifo

namespace faifocode {

class SidebarMachineHeader final : public QWidget {
    Q_OBJECT
  public:
    explicit SidebarMachineHeader(QWidget* parent = nullptr);

    // `alone` is the only machine listed: no fold and no route. `divided` draws a line above.
    void present(const SidebarSection& section, bool expanded, bool alone, bool divided);
    // What waits for the user in the machine's repositories, shown while it is folded.
    void setWaiting(int count);
    // The machine's name as the line draws it, cut in the middle where it does not fit.
    [[nodiscard]] QString shownName() const;
    [[nodiscard]] bool isExpanded() const { return expanded_; }
    // What stands after the name: the route while connected, and what is wrong otherwise.
    [[nodiscard]] QString detailText() const;
    [[nodiscard]] QString routeText() const;
    // The line under the name of a machine that needs a press; empty without one.
    [[nodiscard]] QString repairText() const;
    // The widgets Tab stops at, in order.
    [[nodiscard]] QList<QWidget*> tabStops() const;
    [[nodiscard]] QMenu* createMenu(QWidget* parent);
    [[nodiscard]] QSize sizeHint() const override;

  signals:
    void toggled(const QString& machineId, bool expanded);
    void addRepositoryRequested(const QString& machineId);
    void connectRequested(const QString& machineId);
    void updateRequested(const QString& machineId);
    void showWindowRequested(const QString& machineId);
    void connectionDetailsRequested(const QString& machineId);
    void disconnectRequested(const QString& machineId);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

  private:
    class Fold;
    void refresh();
    void place();
    void repair();
    [[nodiscard]] bool hot() const;
    [[nodiscard]] bool stacked() const;
    void sayFullName(Qt::FocusReason reason);
    [[nodiscard]] QString stateText() const;
    [[nodiscard]] QString buttonText() const;

    SidebarSection section_;
    Fold* fold_;
    faifo::Badge* waitingBadge_;
    faifo::IconButton* more_;
    faifo::IconButton* add_;
    QLabel* repairLabel_;
    faifo::Button* repairButton_;
    int waiting_{0};
    bool expanded_{true};
    bool alone_{false};
    bool divided_{false};
};

} // namespace faifocode
