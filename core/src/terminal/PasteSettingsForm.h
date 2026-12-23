#pragma once

#include "terminal/PasteGuard.h"

#include <QWidget>

class QAbstractButton;

namespace faifo {
class Select;
}

namespace faifocode {

// Controls for PasteGuardSettings: whether to ask, and the number of lines. Each change is saved
// as it is made and applies to the next paste in every window.
class PasteSettingsForm final : public QWidget {
    Q_OBJECT

  public:
    explicit PasteSettingsForm(QWidget* parent = nullptr);

    void resetToDefaults();

  protected:
    void showEvent(QShowEvent* event) override;

  private:
    void setSettings(const PasteGuardSettings& settings);
    void save();

    QAbstractButton* ask_;
    faifo::Select* lineLimit_;
};

// FaifoTerm's paste settings, in a dialog over the window of `anchor`.
void showPasteSettings(QWidget* anchor);

} // namespace faifocode
