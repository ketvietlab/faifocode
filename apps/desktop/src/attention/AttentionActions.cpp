// SPDX-License-Identifier: MPL-2.0
// What the user does on the page. A reply is picked first and sent only by Send reply; a card
// that changed in between is shown again instead of being answered.
#include "attention/AttentionPage.h"

#include "FaifoIcons.h"

#include <QMenu>
#include <QPointer>

#include <algorithm>

namespace faifocode::attention {
namespace {

QString keyOf(const Entry& entry, const Fact& fact) { return entry.key + u'\n' + fact.id; }

} // namespace

bool Page::isFinished(const Entry& entry, const Fact& fact) const {
    const QString key = keyOf(entry, fact);
    const QString identity = fact.question.identity();
    return std::any_of(finished_.cbegin(), finished_.cend(), [&](const Finished& done) {
        return !done.gone && done.key == key && done.identity == identity;
    });
}

void Page::reconcile(const QList<Entry>& entries) {
    QHash<QString, QString> listed;
    for (const Entry& entry : entries)
        for (const Fact& fact : entry.facts)
            listed.insert(keyOf(entry, fact), fact.question.identity());
    // Asked again with other words: it is a new question, with a card of its own.
    finished_.removeIf([&listed](const Finished& done) {
        return listed.contains(done.key) && (done.gone || listed.value(done.key) != done.identity);
    });
    for (Finished& done : finished_)
        done.gone = !listed.contains(done.key);
    for (auto pending = pending_.begin(); pending != pending_.end();) {
        // Its answer is on the way; what comes back says what happened.
        if (pending->state.sending) {
            ++pending;
        } else if (!listed.contains(pending.key())) {
            finished_.append({pending.key(), pending->identity,
                              tr("Answered or changed elsewhere; nothing was sent from here"),
                              pending->destination});
            pending = pending_.erase(pending);
        } else {
            if (listed.value(pending.key()) != pending->identity) {
                pending->identity = listed.value(pending.key());
                pending->state = {.notice = tr("This question changed. Read it again.")};
            }
            ++pending;
        }
    }
}

void Page::pick(const Entry& entry, const Fact& fact, const QString& replyId) {
    const QString key = keyOf(entry, fact);
    if (pending_.value(key).state.sending)
        return;
    pending_.insert(key, {.state = {.replyId = replyId},
                          .identity = fact.question.identity(),
                          .destination = {entry, fact, entry.sessionId}});
    focusNext_ = Focus{QStringLiteral("attentionSend"), entry.key, fact.id, {}};
    scheduleRebuild();
}

void Page::cancel(const QString& key) {
    const auto pending = pending_.constFind(key);
    if (pending == pending_.cend() || pending->state.sending)
        return;
    focusNext_ = Focus{QStringLiteral("attentionReply"), pending->destination.entry.key,
                       pending->destination.fact.id, pending->state.replyId};
    pending_.remove(key);
    scheduleRebuild();
}

Board::Done Page::settling(const QString& key, const QString& done) {
    return [page = QPointer<Page>(this), key, done](const Board::Outcome& outcome) {
        if (page != nullptr)
            page->settle(key, outcome, done);
    };
}

void Page::send(const QString& key) {
    const auto pending = pending_.find(key);
    if (pending == pending_.end() || pending->state.sending || pending->state.replyId.isEmpty())
        return;
    pending->state.sending = true;
    pending->state.error.clear();
    scheduleRebuild();
    // Copied: the answer may come at once and drop the entry.
    const Pending asked = *pending;
    board_.answer(asked.destination.entry.key, asked.destination.fact.id, asked.state.replyId,
                  asked.identity, settling(key, tr("Reply sent")));
}

void Page::markDone(const Entry& entry, const Fact& fact) {
    const QString key = keyOf(entry, fact);
    if (pending_.value(key).state.sending)
        return;
    pending_.insert(key, {.state = {.sending = true},
                          .identity = fact.question.identity(),
                          .destination = {entry, fact, entry.sessionId}});
    scheduleRebuild();
    board_.markDone(entry.key, fact.id, fact.question.identity(),
                    settling(key, tr("Marked as done")));
}

void Page::settle(const QString& key, const Board::Outcome& outcome, const QString& done) {
    const auto pending = pending_.find(key);
    if (pending == pending_.end())
        return;
    if (outcome.succeeded()) {
        finished_.append({key, pending->identity, done, pending->destination});
        pending_.erase(pending);
    } else if (outcome.stale()) {
        pending->state = {.notice = tr("This question changed. Read it again.")};
    } else {
        pending->state.sending = false;
        pending->state.error = outcome.message.isEmpty()
                                   ? tr("It was not sent. Try again.")
                                   : tr("It was not sent: %1").arg(outcome.message);
    }
    scheduleRebuild();
}

void Page::dismiss(const Entry& entry, const QStringList& factIds) {
    const QStringList dismissed = board_.dismiss(entry.key, factIds);
    if (dismissed.isEmpty())
        return;
    dismissed_ = dismissed;
    dismissedText_ = dismissed.size() == 1
                         ? tr("1 failure dismissed")
                         : tr("%1 failures of %2 dismissed").arg(dismissed.size()).arg(entry.title);
    focusNext_ = Focus{QStringLiteral("attentionUndo"), {}, {}, {}};
    scheduleRebuild();
}

void Page::undo() {
    const QStringList dismissed = std::exchange(dismissed_, {});
    dismissedText_.clear();
    board_.restore(dismissed);
    scheduleRebuild();
}

void Page::open(const Entry& entry, const Fact& fact, QWidget* from) {
    if (entry.choices.size() <= 1) {
        emit openRequested(entry.key, fact.id, {});
        return;
    }
    auto* menu = new QMenu(from);
    menu->setObjectName(QStringLiteral("attentionChoices"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    for (const Choice& choice : entry.choices)
        connect(menu->addAction(faifo::Icons::icon(u"chat"), choice.label), &QAction::triggered,
                this, [this, key = entry.key, id = fact.id, session = choice.sessionId] {
                    emit openRequested(key, id, session);
                });
    menu->popup(from->mapToGlobal(QPoint(0, from->height())));
}

} // namespace faifocode::attention
