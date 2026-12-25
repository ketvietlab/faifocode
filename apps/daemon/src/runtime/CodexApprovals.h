#pragma once

#include "runtime/ApprovalQuestion.h"

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace faifocode::daemon {

// The file changes of one Codex item, as visible text (VisibleText.h) that is already cut.
struct ProposedChanges final {
    QString files; // one line for each file, and where it moves to
    qsizetype filesLeftOut{0};
    VisiblePrefix contents; // what changes in each file
    bool contentsKept{true};
    QString outgoingFiles; // `files` without what may be secret, for the outgoing copy
    qsizetype outgoingFilesLeftOut{0};
    bool hidden{false};
};
[[nodiscard]] ProposedChanges proposedChanges(const QJsonArray& changes);

// What Codex said each open file change of a conversation is. Its approval request names only the
// item, so the question needs what came before it: item/fileChange/patchUpdated while the agent
// still writes the patch, then item/started with all of it. Codex 0.154.0 and 0.180.0 send both
// before they ask, so nothing here is older than the request.
//
// Kept in memory, a bounded amount: an item's text is cut, only the latest few keep what changes
// in their files, and the oldest item is dropped when there are many.
class CodexFileChanges final {
  public:
    static constexpr qsizetype maximumItems = 64;
    static constexpr qsizetype itemsWithContents = 8;

    // Follows the notifications that open, change or end a file change; ignores all others.
    void note(const QString& method, const QJsonObject& params);
    void clear();
    [[nodiscard]] ProposedChanges find(const QString& itemId) const { return items_.value(itemId); }

  private:
    void keep(const QString& itemId, const QJsonArray& changes);
    void forget(const QString& itemId);

    QHash<QString, ProposedChanges> items_;
    QStringList order_; // oldest first
};

// The questions for what Codex asks, from its request's `params` (surface 0.154.0). They say what
// the request leaves open instead of guessing it.
[[nodiscard]] ApprovalQuestion codexCommandQuestion(const QJsonObject& params);
[[nodiscard]] ApprovalQuestion codexFileChangeQuestion(const QJsonObject& params,
                                                       const CodexFileChanges& changes);
[[nodiscard]] ApprovalQuestion codexToolQuestion(const QJsonObject& params);

} // namespace faifocode::daemon
