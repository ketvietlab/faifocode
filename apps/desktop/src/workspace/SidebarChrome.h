#pragma once

// The sidebar's own surfaces that the Két kit has no widget for yet, drawn from faifo::Tokens
// at the theme faifo::Appearance shows (#402). Each follows a theme switch by itself.

#include <QPushButton>
#include <QString>
#include <QStringView>
#include <QToolButton>
#include <QWidget>

namespace faifo {
struct ButtonRecipe;
} // namespace faifo

class QColor;

namespace faifocode::sidebar_chrome {

// A token's colour at the theme shown now.
[[nodiscard]] QColor color(QStringView token);

// The thin scroll bar the sidebar shows while scrolling and under the pointer, and hides at
// rest. The kit has no such scroll bar yet, so it stays a style sheet on the scroll bar alone,
// coloured from tokens; only its colour changes, so the viewport width stays put.
[[nodiscard]] QString scrollBarSheet(int zoomPercent, bool scrolling);

// The one-pixel rule between the sidebar's header and its tree, in panel-border.
class Rule final : public QWidget {
  public:
    explicit Rule(QWidget* parent = nullptr);

  protected:
    void paintEvent(QPaintEvent* event) override;
};

// The account row at the sidebar's foot: a panel-border line above it and surface-hover under
// the pointer. Its avatar and lines are child widgets; the button draws no text of its own.
class IdentityButton final : public QToolButton {
  public:
    explicit IdentityButton(QWidget* parent = nullptr);

  protected:
    void paintEvent(QPaintEvent* event) override;
};

// "Show N more" under a repository's conversations: left-aligned text from `indent`, in
// text-secondary, text-main under the pointer.
class TextButton final : public QPushButton {
  public:
    explicit TextButton(QWidget* parent = nullptr);
    void setIndent(int indent);
    [[nodiscard]] int indent() const { return indent_; }
    [[nodiscard]] QSize sizeHint() const override;

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    int indent_{0};
};

// A sidebar button whose page is open: the hover fill, kept, under text-main.
void light(faifo::ButtonRecipe& recipe);

} // namespace faifocode::sidebar_chrome
