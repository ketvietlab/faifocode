#pragma once

#include <QObject>
#include <QPointer>
#include <QWidget>

#include <optional>

class QMainWindow;
class QPoint;
class QTabWidget;
class QWindow;

namespace faifocode {

class AppMenu;

// How the Pro main window draws its top.
enum class HeaderStyle {
    System,   // the system's title bar and the menu bar
    MacBand,  // one band around the window buttons macOS keeps at the left (mac_title_bar)
    MenuBand, // one band that starts with ☰ and leaves room for window buttons
};

// The MenuBand header, on any platform: ☰ with the menus and their keys, the room the window
// buttons take at either end, and the empty space that moves the window. Whoever draws the
// frame and the buttons (WindowsTitleBar on Windows) says how much room they take.
class OneBandHeader final : public QObject {
    Q_OBJECT

  public:
    // The platform's own style unless one is set here; std::nullopt gives that back. A main
    // window reads it when it is built.
    [[nodiscard]] static HeaderStyle style();
    static void setStyle(std::optional<HeaderStyle> style);

    // What a title bar's double-click does.
    static void toggleMaximized(QWindow* window);

    explicit OneBandHeader(QMainWindow* window);

    [[nodiscard]] AppMenu* appMenu() const { return appMenu_; }

    // Logical pixels the window buttons take at the left and right ends of the band. Either
    // may change while the window is open; in full screen the buttons are gone and take none.
    void setButtonsRoom(int left, int right);
    [[nodiscard]] int leftRoom() const;
    [[nodiscard]] int rightRoom() const;
    // The widget that draws the window buttons: its own changes are not the window's layout.
    void setButtonsWidget(QWidget* widget) { buttons_ = widget; }

    // True when `position` (window coordinates) is empty band, which moves the window; false
    // on a control, under the window buttons and below the band.
    [[nodiscard]] bool isDragArea(const QPoint& position) const;

    // Makes a widget's own empty area in the band move the window, as a title bar does. A
    // modal's backdrop becomes one by itself.
    void addDragSurface(QWidget* surface);

    // Keeps the right of a tab widget's tab row clear and makes the row as tall as the band;
    // 0 gives the row back. Its empty space then moves the window.
    void reserveTabRow(QTabWidget* tabs, int room);
    // Says the row under the right end of the band is a tab widget's, which has the panel
    // surface where the other rows have the page's; the window buttons there match it.
    void setEndsInTabRow(bool tabRow);

  signals:
    void endSurfaceChanged(bool tabRow);
    // Something was shown, hidden or resized: the shell decides again what reaches the top.
    void changed();
    // The room at either end is not what it was.
    void roomChanged();

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void schedule();
    void watchForDrag(QObject* widget);

    QMainWindow* window_;
    AppMenu* appMenu_;
    QPointer<QWidget> buttons_;
    QObject* drag_;
    // The band button the keyboard was taken to on purpose.
    QPointer<QWidget> keyboardFocus_;
    bool endsInTabRow_{false};
    int leftRoom_{0};
    int rightRoom_{0};
    bool scheduled_{false};
};

} // namespace faifocode
