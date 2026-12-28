#pragma once

#include "FaifoButton.h"

namespace faifocode {

// The sidebar's way to the Connections page, beside the account. It is checked while that page is
// open. A click leaves the keyboard where it was; Tab, Space and Enter reach it.
class ConnectionsButton final : public faifo::Button {
    Q_OBJECT

  public:
    explicit ConnectionsButton(QWidget* parent = nullptr);

    [[nodiscard]] faifo::ButtonRecipe recipe() const override;
    [[nodiscard]] QSize sizeHint() const override;

  protected:
    void keyPressEvent(QKeyEvent* event) override;
};

} // namespace faifocode
