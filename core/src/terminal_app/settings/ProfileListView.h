#pragma once

#include <QListWidget>

namespace faifocode {

// The profiles in menu order: a row shows the profile's colors, its name and which one is the
// default. Rows are dragged to reorder them.
class ProfileListView final : public QListWidget {
    Q_OBJECT

  public:
    explicit ProfileListView(QWidget* parent = nullptr);

    void reload(const QString& currentId);
    [[nodiscard]] QString currentId() const;

  signals:
    void profileSelected(const QString& id);
};

} // namespace faifocode
