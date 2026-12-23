#pragma once

#include <QWidget>

namespace faifo {
class Select;
}

namespace faifocode {

// Controls for CommandNoticeSettings: what a finished command or a bell shows, and how long a
// command must have run. Each change is saved as it is made and applies in every window.
class CommandNoticeForm final : public QWidget {
    Q_OBJECT

  public:
    explicit CommandNoticeForm(QWidget* parent = nullptr);

    void resetToDefaults();

  private:
    void showSettings();
    void save();

    faifo::Select* mode_;
    faifo::Select* seconds_;
};

// FaifoTerm's command notification settings, in a dialog over the window of `anchor`.
void showCommandNoticeSettings(QWidget* anchor);

} // namespace faifocode
