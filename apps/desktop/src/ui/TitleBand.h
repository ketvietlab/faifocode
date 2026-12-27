#pragma once

#include <QList>
#include <QWidget>

namespace faifo {
class IconButton;
}

namespace faifocode {

// The strip at the top of the window that stands in for the title bar, as in the mock's top
// band: the conversation header's height, with the macOS window buttons on its left when the
// window has none (mac_title_bar) and the sidebar toggle after them. The toggle keeps its place
// in the window whichever band shows it. Dragging the band's empty space moves the window, and a
// double-click does what a title bar's does.
//
// In the menu layout (OneBandHeader) the menu bar takes no room: the band then starts with the
// menu button (☰), with the sidebar toggle after it.
class TitleBand final : public QWidget {
    Q_OBJECT

  public:
    // Points at 100% zoom: the conversation header's height.
    static constexpr int kHeight = 44;
    // Clear shows what is behind it (the sidebar); Page draws the page with a rule beneath.
    enum class Surface { Clear, Page };

    explicit TitleBand(Surface surface, QWidget* parent = nullptr);

    // Where the window buttons end, in points from the window's left edge; 0 while the window
    // keeps its title bar. Set once by the main window before it shows.
    static void setWindowButtonsRight(qreal points);
    [[nodiscard]] static qreal windowButtonsRight();
    // The menu layout: a menu button leads the band. Set once by the main window before it
    // shows.
    static void setMenuLayout(bool enabled);
    // The band's height at an interface zoom, and the toggle's left edge (from the window's)
    // after window buttons that end at `buttonsRight` (0: none shown).
    [[nodiscard]] static int bandHeight(qreal zoom);
    [[nodiscard]] static qreal toggleLeft(qreal zoom, qreal buttonsRight);

    // False in full screen, where macOS hides the window buttons: the toggle then takes their
    // place at the start of the band.
    void setWindowButtonsShown(bool shown);

    [[nodiscard]] faifo::IconButton* sidebarToggle() const { return toggle_; }
    // Shown only in the menu layout.
    [[nodiscard]] faifo::IconButton* menuButton() const { return menu_; }
    // False for a band that does not start at the window's left edge: it holds no menu button
    // or toggle, only the room to drag the window by.
    void setLeadingControls(bool shown);
    // False where there is no sidebar to show or hide; the menu button stays.
    void setToggleShown(bool shown);
    // Places the controls again after the room for the window buttons changed.
    void refresh();
    // Names the toggle for what a click does.
    void setSidebarOpen(bool open);
    // Keys named after the toggle in its tooltip; none when empty.
    void setSidebarKeys(const QString& keys);
    // Where the toggle ends, in pixels from the window's left edge.
    [[nodiscard]] qreal toggleRight() const;

    // Places `widgets`, left to right with `spacing` points between them, at the band's right,
    // `margin` points (both at 100% zoom) from its edge, each centred in its height at its size
    // hint. A widget whose size hint changes is placed again by refresh().
    void setTrailing(const QList<QWidget*>& widgets, int margin, int spacing = 0);

  signals:
    void sidebarToggleClicked();
    void menuRequested();
    // The toggle moved within the window: the window buttons were hidden or shown again.
    void toggleMoved();

  protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void showEvent(QShowEvent* event) override;

  private:
    void relayout();
    void updateToggleToolTip();
    // Whether this window lets the band move it.
    [[nodiscard]] static bool movable();
    // The toggle's left edge from the window's, in pixels.
    [[nodiscard]] qreal toggleX() const;

    Surface surface_;
    faifo::IconButton* menu_{nullptr};
    bool leadingControls_{true};
    bool toggleShown_{true};
    faifo::IconButton* toggle_{nullptr};
    QString sidebarKeys_;
    QList<QWidget*> trailing_;
    int trailingMargin_{0};
    int trailingSpacing_{0};
    bool buttonsShown_{true};
    QPoint pressed_;
    bool pressing_{false};
};

} // namespace faifocode
