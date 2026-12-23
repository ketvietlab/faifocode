#pragma once

#include <QAbstractButton>
#include <QIcon>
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

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    Kind kind_;
    bool nativeHovered_{false};
    bool nativePressed_{false};
    bool restores_{false};
};

// The minimize, maximize and close buttons at the right of the window's top band on Windows,
// where the window has no title bar. They fill the band's height.
class CaptionButtons final : public QWidget {
    Q_OBJECT

  public:
    // Width of one button at 100% zoom, as Windows' own.
    static constexpr int kButtonWidth = 46;
    [[nodiscard]] static int widthFor(qreal zoom);

    explicit CaptionButtons(QWidget* parent);

    [[nodiscard]] CaptionButton* minimizeButton() const { return minimize_; }
    [[nodiscard]] CaptionButton* maximizeButton() const { return maximize_; }
    [[nodiscard]] CaptionButton* closeButton() const { return close_; }
    void setMaximized(bool maximized);
    // Over a tab widget's row the buttons take its panel surface instead of the page's.
    void setOnTabRow(bool onTabRow);
    // Under a dialog's backdrop, as the band beside them is. The glyphs keep their ink: the
    // buttons still work.
    void setDimmed(bool dimmed);

  protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

  private:
    CaptionButton* minimize_;
    CaptionButton* maximize_;
    CaptionButton* close_;
    bool onTabRow_{false};
    bool dimmed_{false};
};

// Three lines (☰): the kit has no menu glyph yet. The kit's buttons tint it like their own.
[[nodiscard]] QIcon appMenuIcon();

} // namespace faifocode
