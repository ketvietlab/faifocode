// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QWidget>

namespace faifocode {
class TerminalView;
}

// Marks and bookmarks drawn over the shipped view, to settle how they look before core draws
// them (#604): a bracket in the gutter of each demo prompt, and a named bookmark on the test run.
class MarksOverlay final : public QWidget {
  public:
    MarksOverlay(faifocode::TerminalView* view, int lineHeight);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

  private:
    faifocode::TerminalView* view_;
    int lineHeight_;
};
