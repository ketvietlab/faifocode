#pragma once

#include "git/GitTypes.h"

#include <QWidget>

class QHBoxLayout;
class QLabel;

namespace faifo {
class Badge;
class Button;
} // namespace faifo

namespace faifocode {

// The bar over a diff: file, scope, size of the change and its actions. In a pane too narrow
// for the actions' names they become icons, and the file name and path end in an ellipsis;
// tooltips and accessible names always carry the whole text.
class GitDiffHeader final : public QWidget {
    Q_OBJECT

  public:
    explicit GitDiffHeader(QWidget* parent = nullptr);

    void setFile(const QString& filePath, GitDiffMode mode);
    void setStats(int additions, int deletions);
    void setOpenEnabled(bool enabled);
    // The state of the action that hides the unchanged rows.
    void setUnchangedRowsHidden(bool hidden);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

  signals:
    void openRequested();
    void unchangedRowsHiddenChanged(bool hidden);
    void copyRequested();
    void refreshRequested();

  protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

  private:
    void applyMetrics();
    void applyInk();
    void showContextName();
    // Names or icons on the actions, whichever this width has room for.
    void arrange();
    [[nodiscard]] int widthWith(bool names) const;

    QHBoxLayout* layout_{nullptr};
    QLabel* file_{nullptr};
    QLabel* stats_{nullptr};
    QLabel* path_{nullptr};
    faifo::Badge* scope_{nullptr};
    faifo::Button* open_{nullptr};
    faifo::Button* context_{nullptr};
    faifo::Button* copy_{nullptr};
    faifo::Button* refresh_{nullptr};
};

} // namespace faifocode
