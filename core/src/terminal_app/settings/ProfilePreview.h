#pragma once

#include "terminal/TerminalProfile.h"

#include <QWidget>

namespace faifocode {

// A few lines of sample output drawn as a tab with this profile draws them.
class ProfilePreview final : public QWidget {
    Q_OBJECT

  public:
    explicit ProfilePreview(QWidget* parent = nullptr);
    void setProfile(const TerminalProfile& profile);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    TerminalProfile profile_;
};

} // namespace faifocode
