// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "attention/AttentionBoard.h"

#include <QWidget>

#include <optional>

class QComboBox;
class QScrollArea;
class QVBoxLayout;

namespace faifo {
class SegmentedControl;
}

namespace faifocode::attention {

// Everything that waits for the user, by what they have to do, on every machine a window shows.
// It only lists and opens: nothing is answered, retried or sent from here. A change of the board
// keeps the reader's place, filters and keyboard focus.
class Page final : public QWidget {
    Q_OBJECT

  public:
    struct Filter final {
        // Empty: every machine, or every repository.
        QString machineId;
        QString repository;
        std::optional<Group> group;

        friend bool operator==(const Filter&, const Filter&) = default;
    };

    explicit Page(Board& board, QWidget* parent = nullptr);

    // A repository belongs to its machine: the same path on two machines is two repositories.
    void setFilter(const Filter& filter);
    [[nodiscard]] const Filter& filter() const { return filter_; }
    [[nodiscard]] QScrollArea* scrollArea() const { return scroll_; }

  signals:
    void openRequested(const QString& entryKey, const QString& factId, const QString& sessionId);
    // The banner of a machine that is not connected.
    void connectionsRequested();

  protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

  private:
    void scheduleRebuild();
    void rebuild();
    void buildControls(QVBoxLayout* column, const QList<Entry>& entries);
    void buildOffline(QVBoxLayout* column);
    void buildGroups(QVBoxLayout* column, const QList<Entry>& entries);
    void buildEmpty(QVBoxLayout* column, bool filtered);
    [[nodiscard]] bool matches(const Entry& entry) const;
    [[nodiscard]] bool roomy() const;

    Board& board_;
    QScrollArea* scroll_;
    Filter filter_;
    bool roomy_{true};
    bool rebuildPending_{false};
};

} // namespace faifocode::attention
