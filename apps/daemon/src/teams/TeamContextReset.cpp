#include "teams/TeamContextReset.h"
#include "agents/UntrustedText.h"
#include "runtime/IdleCompaction.h"
#include "teams/TeamCoordinator.h"

#include <QRegularExpression>
#include <QStringList>
#include <algorithm>

namespace faifocode::daemon::teams::context_reset {
namespace {

QString line(const QString& text, const qsizetype bound) {
    return cutText(untrusted::oneLine(text).trimmed(), bound);
}

// `text` cut to at most `bytes` of UTF-8 at a character boundary, saying so at its end.
QString withinBytes(const QString& text, const qsizetype bytes,
                    const QString& tail = QStringLiteral(
                        "\n(briefing shortened; read the rest with team_get and team_tasks)\n\n")) {
    if (text.toUtf8().size() <= bytes)
        return text;
    QString cut = text;
    const qsizetype room = bytes - tail.toUtf8().size();
    while (!cut.isEmpty() && cut.toUtf8().size() > room)
        cut.chop(std::max<qsizetype>(1, (cut.toUtf8().size() - room) / 4));
    if (!cut.isEmpty() && cut.back().isHighSurrogate())
        cut.chop(1);
    return cut + tail;
}

QStringList restoredSteps(const Task& task) {
    auto summary = steps::briefLines(task, true);
    for (auto& entry : summary)
        entry = withinBytes(untrusted::oneLine(entry), 70, QStringLiteral("…"));
    return summary;
}

QStringList readingList(const Task& task) {
    // Inline-code paths in task requirements are explicit hints supplied by the team.
    static const QRegularExpression path(QStringLiteral(
        R"(`((?:[A-Za-z0-9_-][A-Za-z0-9_.-]*/)+[A-Za-z0-9_-][A-Za-z0-9_.-]*|)"
        R"([A-Za-z0-9_-][A-Za-z0-9_.-]*\.(?:md|rst|txt|cpp|cc|cxx|h|hpp|cmake|py|sh|json|)"
        R"(ya?ml|toml|js|ts|tsx|jsx|css|html|qml|swift|rs|go))`)"));
    QStringList sources{task.description};
    for (const Criterion& criterion : task.criteria)
        sources << criterion.text;
    QStringList files{QStringLiteral("AGENTS.md")};
    for (const QString& source : sources) {
        auto matches = path.globalMatch(source);
        while (matches.hasNext()) {
            const QString file = matches.next().captured(1);
            if (file.size() <= 120 && file != QStringLiteral("node.js") && !files.contains(file))
                files << file;
            if (files.size() == 8)
                return files;
        }
    }
    return files;
}

QString memberName(const Team& team, const QString& sessionId) {
    const Member* member = sessionId.isEmpty() ? nullptr : team.member(sessionId);
    return member ? member->name : QStringLiteral("nobody");
}

// ADR 0142: the task's last review and how to see what changed since, so a later round
// starts from the changes instead of the whole branch. Empty before its first review.
QStringList reviewDelta(const Team& team, const Task& task) {
    QStringList text;
    if (!task.reviewFindings || !review_policy::revision(task.reviewFindings->revision))
        return text;
    const review_policy::Record& record = *task.reviewFindings;
    text << QStringLiteral("Last review: round %1 by %2 at %3.")
                .arg(record.round)
                .arg(memberName(team, record.reviewer), record.revision.left(12));
    constexpr qsizetype shown = 6;
    for (qsizetype index = 0; index < std::min(shown, record.findings.size()); ++index) {
        const review_policy::Finding& finding = record.findings.at(index);
        text << QStringLiteral("- %1 %2, %3: %4")
                    .arg(finding.id, finding.severity, finding.status, line(finding.evidence, 200));
    }
    if (record.findings.size() > shown)
        text << QStringLiteral("- %1 more findings; read them with team_tasks task_id=%2.")
                    .arg(record.findings.size() - shown)
                    .arg(task.id);
    text << QStringLiteral("Changes since that review: git diff %1..HEAD in the task worktree. "
                           "Start from them and read the rest of the branch only where they "
                           "need it.")
                .arg(record.revision);
    return text;
}

QStringList lastHistory(const Team& team, const Task& task) {
    QStringList text;
    const qsizetype first = std::max<qsizetype>(0, task.history.size() - briefingHistory);
    if (first < task.history.size()) {
        text << QStringLiteral("Last history entries:");
        for (qsizetype index = first; index < task.history.size(); ++index) {
            const HistoryEntry& entry = task.history.at(index);
            text << QStringLiteral("- %1 %2 (%3): %4")
                        .arg(entry.at, entry.kind, memberName(team, entry.actor),
                             line(entry.text, 280));
        }
    }
    return text;
}

} // namespace

QString memberTask(const Team& team, const Member& member, const QString& hint) {
    if (member.role == role::leader)
        return {};
    if (!hint.isEmpty() && team.task(hint))
        return hint;
    const auto* plan = team.activePlanningRound();
    if (member.role == role::reviewer && plan && plan->reviewer == member.sessionId &&
        !plan->pullRequest.isEmpty() && hint == QStringLiteral("planning/") + plan->id)
        return hint;
    if (member.role == role::reviewer) {
        const ReviewSlot* slot = team.reviewSlot(member.sessionId);
        return slot ? slot->reviewing : QString{};
    }
    for (const Task& task : team.tasks)
        if (task.owner == member.sessionId && task.state == state::inProgress)
            return task.id;
    return {};
}

bool cacheWentCold(const Team& team, const ThreadActivity& activity) {
    if (team.contextResetIdleMinutes <= 0 || !activity.lastTurnEnded.isValid() ||
        !activity.now.isValid() || activity.contextTokens < minimumColdContextTokens)
        return false;
    return activity.lastTurnEnded.msecsTo(activity.now) >=
           qint64(team.contextResetIdleMinutes) * 60 * 1000;
}

QString decide(const Team& team, const Member& member, std::optional<ContextMark>& mark,
               const QString& task, const QString& thread, const qint64 turnSequence,
               const ThreadActivity& activity) {
    // The leader works across tasks and is never reset (ADR 0114 §11 as amended): no reason, and
    // no mark is kept for it.
    const auto isPlan = [](const QString& key) {
        return key.startsWith(QStringLiteral("planning/"));
    };
    const bool planBoundary = isPlan(task) || (mark && isPlan(mark->task));
    if ((team.contextReset == never && !planBoundary) || member.role == role::leader)
        return {};
    // A context the team has not seen: a member's first, or one a provider handoff began.
    if (!mark || thread.isEmpty() || (!mark->thread.isEmpty() && mark->thread != thread)) {
        // Contexts parked for other tasks stay with the new one (ADR 0142).
        QHash<QString, ParkedContext> parked =
            mark ? mark->parked : QHash<QString, ParkedContext>{};
        if (isPlan(task) && !thread.isEmpty()) {
            mark =
                ContextMark{.thread = thread, .since = turnSequence, .parked = std::move(parked)};
            return taskChanged;
        }
        mark = ContextMark{
            .task = task, .thread = thread, .since = turnSequence, .parked = std::move(parked)};
        return {};
    }
    // The fresh thread of the last reset, now that the provider has named it.
    if (mark->thread.isEmpty())
        mark->thread = thread;
    if (planBoundary && mark->task != task)
        return taskChanged;
    if ((team.contextReset == taskAndThreshold || contextPerTask(member)) && !task.isEmpty()) {
        if (mark->task.isEmpty())
            mark->task = task;
        else if (mark->task != task)
            return taskChanged;
    }
    if (contextPerTask(member))
        return {};
    if (team.contextResetTurns > 0 && turnSequence - mark->since >= team.contextResetTurns)
        return thresholdReached;
    if (team.contextResetTokens > 0 && activity.contextTokens >= team.contextResetTokens)
        return contextSize;
    if (cacheWentCold(team, activity))
        return cacheCold;
    return {};
}

QString briefing(const Team& team, const Member& member, const QString& taskId) {
    QStringList text{
        QStringLiteral("[FaifoCode team briefing] Team \"%1\".").arg(line(team.name, 160)),
        QStringLiteral("Goal: %1").arg(line(team.goal, 600))};
    QString you = QStringLiteral("You are the %1").arg(member.role);
    if (!member.lane.isEmpty())
        you += QStringLiteral(" of lane \"%1\"").arg(line(member.lane, 120));
    text << you + QLatin1Char('.');
    if (const Task* task = taskId.isEmpty() ? nullptr : team.task(taskId)) {
        text << QString{}
             << QStringLiteral("Your task %1 \"%2\": %3, round %4, owner %5.")
                    .arg(task->id, line(task->title, 200), task->state)
                    .arg(task->round)
                    .arg(memberName(team, task->owner));
        if (!task->worktree.isEmpty())
            text << QStringLiteral("Worktree: %1").arg(task->worktree);
        QString excerpts;
        const auto context = TeamCoordinator::sddTaskContext(team, *task, &excerpts);
        if (!context.isEmpty()) {
            text << context
                 << QStringLiteral(
                        "Read the full task with team_tasks task_id=%1, the team with team_get.")
                        .arg(task->id)
                 << QStringLiteral("Acceptance criteria (summary):") << restoredSteps(*task);
            if (!excerpts.isEmpty())
                text << excerpts;
        } else {
            text << QStringLiteral("Files to read in the task worktree:");
            for (const QString& file : readingList(*task))
                text << QStringLiteral("- %1").arg(file);
            if (!task->description.isEmpty())
                text << QStringLiteral("Task summary: %1").arg(line(task->description, 360));
            if (!task->criteria.isEmpty()) {
                text << QStringLiteral("Acceptance criteria (summary):");
                for (const Criterion& criterion : task->criteria)
                    text << QStringLiteral("- [%1] %2")
                                .arg(criterion.met ? QStringLiteral("x") : QStringLiteral(" "),
                                     line(criterion.text, 240));
            }
            text << QStringLiteral(
                        "Read the full task with team_tasks task_id=%1, the team with team_get.")
                        .arg(task->id);
        }
        text << reviewDelta(team, *task);
        text << lastHistory(team, *task);
    } else if (const auto* plan = team.activePlanningRound();
               plan && taskId == QStringLiteral("planning/") + plan->id) {
        text << QStringLiteral(
                    "Review %1, plan round %2 and revision %3 at %4. Read the exact "
                    "Markdown using team_planning_read. The context belongs to this plan PR.")
                    .arg(plan->pullRequest, plan->id)
                    .arg(plan->revision)
                    .arg(plan->commit);
    } else {
        text << QString{}
             << QStringLiteral("Read your tasks with team_tasks mine=true, the team with "
                               "team_get.");
    }
    return withinBytes(text.join(QLatin1Char('\n')) + QStringLiteral("\n\n"), maximumBriefingBytes);
}

bool contextPerTask(const Member& member) { return member.role == role::reviewer; }

bool resumable(const Team& team, const Member& member, const ParkedContext& parked,
               const QString& adapter, const QDateTime& now) {
    if (parked.thread.isEmpty() || adapter.isEmpty() || parked.adapter != adapter)
        return false;
    if (contextPerTask(member))
        return true;
    if (team.contextResetTurns > 0 && parked.turns >= team.contextResetTurns)
        return false;
    if (team.contextResetTokens > 0 && parked.contextTokens >= team.contextResetTokens)
        return false;
    return !cacheWentCold(
        team,
        {.lastTurnEnded = parked.lastTurnEnded, .contextTokens = parked.contextTokens, .now = now});
}

void keepParked(const Team& team, const Member& member, QHash<QString, ParkedContext>& parked) {
    parked.removeIf([&](const auto& entry) {
        if (const auto* plan = team.activePlanningRound();
            plan && entry.key() == QStringLiteral("planning/") + plan->id &&
            plan->reviewer == member.sessionId)
            return false;
        const Task* task = team.task(entry.key());
        return !task || task->state == state::done;
    });
    const qsizetype bound =
        contextPerTask(member) ? maximumReviewerContexts : maximumParkedContexts;
    while (parked.size() > bound) {
        auto oldest = parked.begin();
        for (auto it = parked.begin(); it != parked.end(); ++it)
            if (it->lastTurnEnded < oldest->lastTurnEnded)
                oldest = it;
        parked.erase(oldest);
    }
}

QString unfinishedReviewTask(const Team& team, const QString& sessionId, const QString& thread) {
    const Member* member = team.member(sessionId);
    const auto context = team.contexts.constFind(sessionId);
    if (!member || member->role != role::reviewer || context == team.contexts.cend() ||
        (!context->thread.isEmpty() && context->thread != thread))
        return {};
    const Task* task = team.task(context->task);
    return task && task->state != state::done ? task->id : QString{};
}

int appliedContextLimit(const Team& team, const QString& sessionId, const QString& provider,
                        const QString& thread) {
    const Member* member = team.member(sessionId);
    if (!member)
        return 0;
    const bool off = team.contextReset == context_reset::never;
    if (member->role == role::developer)
        return off ? 0 : team.contextResetTokens;
    if (!idle_compaction::compactsAfterTurn(provider) ||
        (off && member->role == role::reviewer &&
         unfinishedReviewTask(team, sessionId, thread).isEmpty()))
        return 0;
    return team.compactTokens(member->role);
}

QString resumeNote(const Team& team, const Member& member, const QString& taskId) {
    const Task* task = taskId.isEmpty() ? nullptr : team.task(taskId);
    if (!task)
        return taskId.startsWith(QStringLiteral("planning/")) ? briefing(team, member, taskId)
                                                              : QString{};
    QStringList text{
        QStringLiteral("[FaifoCode context resumed] You worked on other tasks since; this is the "
                       "context you had for task %1 \"%2\", which continues here.")
            .arg(task->id, line(task->title, 200)),
        QStringLiteral("It is now %1, round %2, owner %3; you are its %4.")
            .arg(task->state)
            .arg(task->round)
            .arg(memberName(team, task->owner), member.role)};
    if (!task->worktree.isEmpty())
        text << QStringLiteral("Worktree: %1").arg(task->worktree);
    QString excerpts;
    if (const auto context = TeamCoordinator::sddTaskContext(team, *task, &excerpts);
        !context.isEmpty()) {
        text << context
             << QStringLiteral("Read the full task with team_tasks task_id=%1.").arg(task->id)
             << restoredSteps(*task);
        if (!excerpts.isEmpty())
            text << excerpts;
    }
    text << reviewDelta(team, *task) << lastHistory(team, *task);
    return withinBytes(text.join(QLatin1Char('\n')) + QStringLiteral("\n\n"), maximumBriefingBytes);
}

} // namespace faifocode::daemon::teams::context_reset
