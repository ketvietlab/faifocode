#pragma once

#include <QAbstractListModel>
#include <QVariantList>

namespace faifocode {

// The sidebar's conversations, kept row by row. Each row is one conversation map under the
// single role `modelData`. sync() matches rows by their "id": a changed conversation updates
// its row in place and a reordered one moves, so the list keeps its delegates and its scroll
// position when the active conversation, a status or a title changes.
class ConversationListModel final : public QAbstractListModel {
    Q_OBJECT
  public:
    using QAbstractListModel::QAbstractListModel;

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    void sync(const QVariantList& conversations);

  private:
    QVariantList rows_;
};

} // namespace faifocode
