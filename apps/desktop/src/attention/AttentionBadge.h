// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "attention/AttentionCounts.h"

#include <QAbstractButton>

#include <optional>

class QMenu;

namespace faifo {
class Badge;
}

namespace faifocode::attention {

// How many entries of a repository wait for the user, beside its name in the sidebar. Hidden at
// zero. Its menu opens Attention at one group of that repository or at all of them.
class RepositoryBadge final : public QAbstractButton {
    Q_OBJECT

  public:
    explicit RepositoryBadge(const QString& repositoryName, QWidget* parent = nullptr);

    void setCounts(const Counts& counts);
    [[nodiscard]] const Counts& counts() const { return counts_; }
    // The caller owns the menu.
    [[nodiscard]] QMenu* createMenu(QWidget* parent);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

  signals:
    // No group asks for all of them.
    void requested(std::optional<faifocode::attention::Group> group);

  protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

  private:
    void placeBadge();

    QString repositoryName_;
    faifo::Badge* badge_;
    Counts counts_;
};

} // namespace faifocode::attention
