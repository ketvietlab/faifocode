// Several conversations and teams selected in the sidebar for actions on all of them.
#include "FaifoSidebarTree.h"
#include "workspace/SidebarRepositoryList.h"

#include <QGuiApplication>

#include <algorithm>
#include <utility>

namespace faifocode {

namespace {

const QString kConversationKey = QStringLiteral("c:");
const QString kTeamKey = QStringLiteral("t:");

QString rowKey(const QWidget* row) {
    const QString id = row->property("conversationId").toString();
    return id.isEmpty() ? QString() : kConversationKey + id;
}

QString branchKey(const QWidget* branch) {
    const QWidget* folder = branch->parentWidget();
    const QString id = folder == nullptr ? QString() : folder->property("teamId").toString();
    return id.isEmpty() ? QString() : kTeamKey + id;
}

} // namespace

QStringList SidebarRepositoryList::selectedKeys() const {
    QStringList keys;
    for (const QString& key : shownSelectionKeys())
        if (selection_.contains(key))
            keys.append(key);
    return keys;
}

void SidebarRepositoryList::clearSelection() {
    selection_.clear();
    selectionAnchor_.clear();
    presentSelection();
}

QStringList SidebarRepositoryList::shownSelectionKeys() const {
    QVector<std::pair<int, QString>> shown;
    for (auto* row : findChildren<faifo::SidebarRow*>())
        if (const QString key = rowKey(row); !key.isEmpty() && row->isVisibleTo(this))
            shown.append({row->mapTo(this, QPoint()).y(), key});
    for (auto* branch : findChildren<faifo::SidebarTeamBranch*>())
        if (const QString key = branchKey(branch); !key.isEmpty() && branch->isVisibleTo(this))
            shown.append({branch->mapTo(this, QPoint()).y(), key});
    std::ranges::stable_sort(shown, {}, &std::pair<int, QString>::first);
    QStringList keys;
    for (const auto& [y, key] : shown)
        keys.append(key);
    return keys;
}

QString SidebarRepositoryList::currentSelectionKey() const {
    for (auto* row : findChildren<faifo::SidebarRow*>())
        if (row->property("selectedConversation").toBool())
            return rowKey(row);
    return {};
}

bool SidebarRepositoryList::selectionClick(const QString& key) {
    Qt::KeyboardModifiers modifiers = std::exchange(clickModifiers_, Qt::NoModifier);
    if (modifiers == Qt::NoModifier)
        modifiers = QGuiApplication::keyboardModifiers();
    // Qt reports ⌘ as Control on macOS.
    if (modifiers.testFlag(Qt::ControlModifier)) {
        if (selection_.isEmpty())
            if (const QString current = currentSelectionKey(); !current.isEmpty())
                selection_.insert(current);
        if (!selection_.remove(key))
            selection_.insert(key);
        selectionAnchor_ = key;
        emit selectionStarted(machineId_);
        return true;
    }
    if (modifiers.testFlag(Qt::ShiftModifier)) {
        emit selectionStarted(machineId_);
        const QStringList shown = shownSelectionKeys();
        QString anchor = selectionAnchor_;
        if (!shown.contains(anchor))
            anchor = currentSelectionKey();
        const auto from = shown.indexOf(anchor);
        const auto to = shown.indexOf(key);
        selection_.clear();
        if (from < 0 || to < 0) {
            selection_.insert(key);
            selectionAnchor_ = key;
            return true;
        }
        for (auto index = std::min(from, to); index <= std::max(from, to); ++index)
            selection_.insert(shown.at(index));
        selectionAnchor_ = anchor;
        return true;
    }
    selectionAnchor_ = key;
    if (!selection_.isEmpty()) {
        selection_.clear();
        presentSelection();
    }
    return false;
}

bool SidebarRepositoryList::selectionMenu(const QString& key) {
    if (!selection_.contains(key)) {
        if (!selection_.isEmpty())
            clearSelection();
        return false;
    }
    const QStringList keys = selectedKeys();
    if (keys.size() < 2)
        return false;
    QHash<QString, faifo::SidebarRow*> rows;
    for (auto* row : findChildren<faifo::SidebarRow*>())
        if (const QString rowId = rowKey(row); !rowId.isEmpty())
            rows.insert(rowId, row);
    QVariantList conversations;
    QStringList teamIds;
    for (const QString& selected : keys) {
        if (selected.startsWith(kTeamKey)) {
            teamIds.append(selected.mid(kTeamKey.size()));
            continue;
        }
        const auto* row = rows.value(selected);
        if (row == nullptr)
            continue;
        conversations.append(QVariantMap{
            {QStringLiteral("path"), row->property("worktreePath")},
            {QStringLiteral("id"), row->property("conversationId")},
            {QStringLiteral("sessionId"), row->property("sessionId")},
            {QStringLiteral("teamRole"), row->property("teamRole")},
        });
    }
    emit selectionContextMenuRequested(conversations, teamIds, machineId_);
    return true;
}

void SidebarRepositoryList::presentSelection() {
    QSet<QString> present;
    for (auto* row : findChildren<faifo::SidebarRow*>()) {
        const QString key = rowKey(row);
        if (key.isEmpty())
            continue;
        present.insert(key);
        row->setChecked(row->property("selectedConversation").toBool() || selection_.contains(key));
    }
    for (auto* branch : findChildren<faifo::SidebarTeamBranch*>()) {
        const QString key = branchKey(branch);
        if (key.isEmpty())
            continue;
        present.insert(key);
        const bool selected = selection_.contains(key);
        branch->parentWidget()->setProperty("multiSelected", selected);
        branch->setSelected(selected || branch->parentWidget()->property("dropping").toBool());
    }
    selection_.intersect(present);
    if (!present.contains(selectionAnchor_))
        selectionAnchor_.clear();
}

} // namespace faifocode
