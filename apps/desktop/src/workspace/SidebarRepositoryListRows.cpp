// A conversation of the sidebar tree is one line (faifo::SidebarRow): the state's own mark and
// colour, the title and #number; a finished, unread one is a dot and a semibold title. The role,
// the state in words, what started the turn and the worktree are in the hint and the accessible
// description. Conversations carry no user tags (ADR 0117).
#include "FaifoSidebarTree.h"
#include "workspace/SidebarRepositoryList.h"
#include "workspace/SidebarRepositoryListDetail.h"

#include <QFileInfo>

namespace faifocode {
namespace sidebar_list {

bool gatheringUpdates(const QVariantMap& conversation) {
    return !conversation.value(QStringLiteral("gathering")).toString().isEmpty() &&
           !conversation.value(QStringLiteral("running")).toBool();
}

faifo::ConversationStatus conversationStatus(const QVariantMap& conversation) {
    using Status = faifo::ConversationStatus;
    const auto status = conversation.value(QStringLiteral("status")).toString().toLower();
    if (conversation.value(QStringLiteral("needsInput")).toBool() || status.contains("input") ||
        status.contains("question") || status == QStringLiteral("waiting for your answer…"))
        return Status::NeedsInput;
    if (conversation.value(QStringLiteral("awaitingReply")).toBool())
        return Status::AwaitingReply;
    if (conversation.value(QStringLiteral("running")).toBool())
        return Status::Working;
    // The turn ended but a job it started is live: it wakes the conversation when it ends,
    // so the row is neither done nor the user's to answer.
    const bool waitsOnJob = conversation.value(QStringLiteral("liveJobs")).toInt() > 0;
    if (status.contains("fail") || status.contains("error") || status.contains("disconnect") ||
        status.contains("missing") || status.contains("not found"))
        return Status::Error;
    // So does a team's leader whose next turn is held for more updates.
    if (waitsOnJob || gatheringUpdates(conversation))
        return Status::WaitingOnTask;
    if (status.contains("stop"))
        return Status::Stopped;
    return conversation.value(QStringLiteral("started")).toBool() ? Status::Completed
                                                                  : Status::NotStarted;
}

QString runningAgentSender(const QVariantMap& conversation) {
    return conversation.value(QStringLiteral("running")).toBool()
               ? conversation.value(QStringLiteral("agentTurnNumber")).toString()
               : QString();
}

} // namespace sidebar_list

namespace {

// A team member's role is the label of its locked tag; the team sets it (#467).
QString roleOf(const QVariantMap& conversation) {
    for (const QVariant& value : conversation.value(QStringLiteral("tags")).toList()) {
        const QVariantMap tag = value.toMap();
        if (tag.value(QStringLiteral("locked")).toBool())
            return tag.value(QStringLiteral("label")).toString().trimmed();
    }
    return {};
}

// The job a resting turn waits on: "Queued · Title", "Title", or "Title and 2 more".
QString jobOf(const QVariantMap& conversation) {
    const int live = conversation.value(QStringLiteral("liveJobs")).toInt();
    if (live == 0 || conversation.value(QStringLiteral("running")).toBool())
        return {};
    QString title = conversation.value(QStringLiteral("jobTitle")).toString();
    if (title.isEmpty())
        title = QObject::tr("Background job");
    if (live > 1)
        return QObject::tr("%1 and %n more", nullptr, live - 1).arg(title);
    if (conversation.value(QStringLiteral("queuedJobs")).toInt() == 1)
        return QObject::tr("Queued · %1").arg(title);
    return title;
}

// What started the running turn: "Message from #12 · Title", or a reply; else the job a
// resting turn waits on.
QString originOf(const QVariantMap& conversation) {
    const QString sender = sidebar_list::runningAgentSender(conversation);
    if (sender.isEmpty())
        return jobOf(conversation);
    const QString title = conversation.value(QStringLiteral("agentTurnTitle")).toString();
    return (conversation.value(QStringLiteral("agentTurnReply")).toBool()
                ? QObject::tr("Reply from #%1")
                : QObject::tr("Message from #%1"))
               .arg(sender) +
           (title.isEmpty() ? QString() : QStringLiteral(" · ") + title);
}

} // namespace

faifo::SidebarRow* SidebarRepositoryList::createRow(QWidget* parent,
                                                    const QVariantMap& conversation,
                                                    const int level) {
    const QString id = conversation.value(QStringLiteral("id")).toString();
    const QString worktreePath = conversation.value(QStringLiteral("path")).toString();
    QString title = conversation.value(QStringLiteral("title")).toString();
    if (title.isEmpty())
        title = tr("New conversation");

    auto* row = new faifo::SidebarRow(title, parent);
    row->setObjectName(QStringLiteral("productConversationButton"));
    row->setProperty("worktreePath", worktreePath);
    row->setProperty("conversationId", id);
    row->setProperty("sessionId", conversation.value(QStringLiteral("sessionId")));
    row->setLevel(level);
    row->installEventFilter(this);
    row->setCheckable(true);
    row->setContextMenuPolicy(Qt::CustomContextMenu);
    // ADR 0027: agents and the user call a conversation by this number.
    row->setNumber(conversation.value(QStringLiteral("number")).toString());
    // The worktree is an attribute of the conversation; name it without a machine path.
    row->setWorktree(QFileInfo(worktreePath).fileName());
    updateRow(row, conversation);
    connect(row, &QAbstractButton::clicked, this, [this, row, worktreePath, id] {
        if (selectionClick(QStringLiteral("c:") + id)) {
            presentSelection();
            return;
        }
        markConversationSeen(id);
        // Selection follows the session manager; the refresh re-checks the row.
        row->setChecked(row->property("selectedConversation").toBool());
        emit conversationRequested(worktreePath, id, machineId_);
    });
    connect(row, &QWidget::customContextMenuRequested, this, [this, worktreePath, id] {
        if (!selectionMenu(QStringLiteral("c:") + id))
            emit conversationContextMenuRequested(worktreePath, id, machineId_);
    });
    if (buildingRows_ != nullptr)
        buildingRows_->insert(id, row);
    return row;
}

void SidebarRepositoryList::updateRow(faifo::SidebarRow* row,
                                      const QVariantMap& conversation) const {
    const QString id = conversation.value(QStringLiteral("id")).toString();
    const bool selected = conversation.value(QStringLiteral("selected")).toBool();
    const bool seen =
        conversation.value(QStringLiteral("seen")).toBool() || seenConversationIds_.contains(id);
    const auto status = sidebar_list::conversationStatus(conversation);
    row->setProperty("selectedConversation", selected);
    row->setChecked(selected || selection_.contains(QStringLiteral("c:") + id));
    row->setStatus(status);
    // The clock is the kit's mark for a turn that comes by itself; the words say which one.
    const bool gathering = status == faifo::ConversationStatus::WaitingOnTask &&
                           sidebar_list::gatheringUpdates(conversation);
    row->setStatusLabel(gathering ? conversation.value(QStringLiteral("gathering")).toString()
                                  : QString());
    // What the leader last said may still be unread: its title stays semibold under the clock.
    row->setUnread((status == faifo::ConversationStatus::Completed || gathering) && !seen);
    row->setProperty("unread", row->isUnread());
    const QString role = roleOf(conversation);
    row->setRole(role);
    const QString origin = gathering
                               ? conversation.value(QStringLiteral("gatheringNext")).toString()
                               : originOf(conversation);
    row->setStatusDetail(origin);

    const QString number = conversation.value(QStringLiteral("number")).toString();
    const QString title = row->text();
    const QString numbered =
        number.isEmpty() ? title : QLatin1Char('#') + number + QLatin1Char(' ') + title;
    // The row's accessible name and description are the kit's: "title, #number", then the role,
    // the state in words with what started the turn, and the worktree. The hint of a resting
    // pointer says the same on lines of their own.
    QStringList hint{numbered};
    hint << (role.isEmpty() ? row->stateText() : role + QStringLiteral(" · ") + row->stateText());
    hint << QFileInfo(row->property("worktreePath").toString()).fileName();
    row->setToolTip(hint.join(QLatin1Char('\n')));
}

} // namespace faifocode
