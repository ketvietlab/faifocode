#pragma once

#include "FaifoButton.h"

namespace faifocode {

// The bell at the sidebar's top right, with what waits for the user counted next to it in a chip
// filled with the accent. It is checked while the Attention page is open. A click leaves the
// keyboard where it was; Tab, Space and Enter reach it.
class AttentionBell final : public faifo::Button {
    Q_OBJECT

  public:
    explicit AttentionBell(QWidget* parent = nullptr);

    // Zero shows the bell alone; from 100 the number reads "99+". The tooltip and the
    // accessible description always say the real number.
    void setCount(int total);
    [[nodiscard]] static QString countText(int total);
    // The widest the bell gets, so room kept for it does not change with the count.
    [[nodiscard]] int widestWidth() const;

    [[nodiscard]] faifo::ButtonRecipe recipe() const override;
    [[nodiscard]] QSize sizeHint() const override;

  protected:
    void keyPressEvent(QKeyEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

  private:
    [[nodiscard]] static int side();
    [[nodiscard]] int widthFor(const QString& count) const;
    [[nodiscard]] QFont countFont() const;
    [[nodiscard]] QSizeF chipSize(const QString& count) const;
};

} // namespace faifocode
