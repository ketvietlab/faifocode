#include "agent/ConversationListModel.h"

#include <QSet>

namespace faifocode {
namespace {
QString idOf(const QVariant& conversation) {
    return conversation.toMap().value(QStringLiteral("id")).toString();
}
} // namespace

int ConversationListModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant ConversationListModel::data(const QModelIndex& index, const int role) const {
    if (!index.isValid() || index.row() >= rows_.size() || role != Qt::UserRole)
        return {};
    return rows_.at(index.row());
}

QHash<int, QByteArray> ConversationListModel::roleNames() const {
    return {{Qt::UserRole, QByteArrayLiteral("modelData")}};
}

void ConversationListModel::sync(const QVariantList& conversations) {
    QSet<QString> wanted;
    for (const auto& conversation : conversations)
        wanted.insert(idOf(conversation));
    for (int row = static_cast<int>(rows_.size()) - 1; row >= 0; --row) {
        if (wanted.contains(idOf(rows_.at(row))))
            continue;
        beginRemoveRows({}, row, row);
        rows_.removeAt(row);
        endRemoveRows();
    }
    for (int target = 0; target < conversations.size(); ++target) {
        const auto& conversation = conversations.at(target);
        const QString id = idOf(conversation);
        int found = -1;
        for (int row = target; row < rows_.size(); ++row) {
            if (idOf(rows_.at(row)) == id) {
                found = row;
                break;
            }
        }
        if (found < 0) {
            beginInsertRows({}, target, target);
            rows_.insert(target, conversation);
            endInsertRows();
            continue;
        }
        if (found != target) {
            beginMoveRows({}, found, found, {}, target);
            rows_.move(found, target);
            endMoveRows();
        }
        if (rows_.at(target) != conversation) {
            rows_[target] = conversation;
            const auto changed = index(target);
            emit dataChanged(changed, changed, {Qt::UserRole});
        }
    }
}

} // namespace faifocode
