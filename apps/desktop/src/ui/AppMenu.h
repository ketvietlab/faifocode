#pragma once

#include <QObject>
#include <QPointer>

class QMainWindow;
class QMenu;
class QPoint;

namespace faifocode {

// The menu bar as one button (☰), for a window whose top band has no room for it. The bar stays
// the single source of the menus and keeps its shortcuts and Alt mnemonics; it only takes no
// height. ☰, F10 and Alt on its own open its menus as one vertical menu.
class AppMenu final : public QObject {
    Q_OBJECT

  public:
    explicit AppMenu(QMainWindow* window);

    // Opens the menu with its top left at `position` (window coordinates).
    void open(const QPoint& position);
    // Where F10 and Alt open it: under the ☰ button.
    void open();
    [[nodiscard]] QMenu* menu() const;

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    QMainWindow* window_;
    QPointer<QMenu> menu_;
    // Alt went down and nothing else has happened since.
    bool altAlone_{false};
};

} // namespace faifocode
