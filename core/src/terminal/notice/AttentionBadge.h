#pragma once

#include <QIcon>
#include <QWidget>

namespace faifocode {

// Why a pane wants to be looked at, the most urgent last: a tab shows the greatest of its panes'.
enum class Attention { None, Bell, Finished, Succeeded, Failed };

// In words, for a tooltip and assistive technology.
[[nodiscard]] QString attentionText(Attention attention);
// Drawn in one colour, for a button that tints its icon.
[[nodiscard]] QIcon attentionIcon(Attention attention);

// The mark itself: on a tab as its icon alone, over a pane on a plate that keeps it readable.
class AttentionBadge final : public QWidget {
  public:
    enum class Place { Tab, Pane };

    explicit AttentionBadge(Place place, QWidget* parent = nullptr);

    [[nodiscard]] Attention attention() const noexcept { return attention_; }
    void setAttention(Attention attention);
    [[nodiscard]] QSize sizeHint() const override;

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    Place place_;
    Attention attention_{Attention::None};
};

} // namespace faifocode
