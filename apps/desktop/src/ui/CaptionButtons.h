#pragma once

#include <QAbstractButton>
#include <QIcon>
#include <QList>
#include <QWidget>

namespace faifocode {

// One of the three window buttons. It paints the kit's tokens, so it follows the app's theme
// rather than the system's.
class CaptionButton final : public QAbstractButton {
    Q_OBJECT

  public:
    enum class Kind { Minimize, Maximize, Close };

    CaptionButton(Kind kind, QWidget* parent);

    // The maximize button answers Windows as a caption button (for Snap Layouts), so its hover
    // and press arrive from the native frame instead of as widget events.
    void setNativeState(bool hovered, bool pressed);
    // Draws the restore glyph in place of the maximize one.
    void setRestores(bool restores);
    // Draws the glyph in a quieter ink, as in a window that is not the active one. Under the
    // pointer it has its full ink back.
    void setQuiet(bool quiet);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    Kind kind_;
    bool nativeHovered_{false};
    bool nativePressed_{false};
    bool restores_{false};
    bool quiet_{false};
};

// The minimize, maximize and close buttons at an end of the window's top band, where the window
// has no title bar: all three at the right on Windows, the desktop's own choice on Linux. They
// fill the band's height.
class CaptionButtons final : public QWidget {
    Q_OBJECT

  public:
    // Width of one button at 100% zoom, as Windows' own.
    static constexpr int kButtonWidth = 46;
    [[nodiscard]] static int widthFor(qreal zoom, int buttons = 3);

    // What the buttons lie on, which they paint themselves.
    enum class Surface {
        Page,    // the page, with a rule beneath
        TabRow,  // a tab widget's row
        Sidebar, // the sidebar's band, which has no rule
    };

    explicit CaptionButtons(QWidget* parent);

    [[nodiscard]] CaptionButton* minimizeButton() const { return minimize_; }
    [[nodiscard]] CaptionButton* maximizeButton() const { return maximize_; }
    [[nodiscard]] CaptionButton* closeButton() const { return close_; }
    // The buttons shown, from left to right; all three unless set.
    void setKinds(const QList<CaptionButton::Kind>& kinds);
    void setMaximized(bool maximized);
    // False while the window is not the active one.
    void setActive(bool active);
    void setSurface(Surface surface);
    // Over a tab widget's row the buttons take its panel surface instead of the page's.
    void setOnTabRow(bool onTabRow);
    // Under a dialog's backdrop, as the band beside them is. The glyphs keep their ink: the
    // buttons still work.
    void setDimmed(bool dimmed);

  protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

  private:
    [[nodiscard]] CaptionButton* button(CaptionButton::Kind kind) const;
    void updateAll();
    void placeButtons();

    CaptionButton* minimize_;
    CaptionButton* maximize_;
    CaptionButton* close_;
    QList<CaptionButton::Kind> kinds_{CaptionButton::Kind::Minimize, CaptionButton::Kind::Maximize,
                                      CaptionButton::Kind::Close};
    Surface surface_{Surface::Page};
    bool dimmed_{false};
};

// Three lines (☰): the kit has no menu glyph yet. The kit's buttons tint it like their own.
[[nodiscard]] QIcon appMenuIcon();

} // namespace faifocode
