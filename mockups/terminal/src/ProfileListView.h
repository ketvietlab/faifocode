// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QListWidget>

// The profiles in menu order: a row shows the profile's colours, its name and which one is the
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
