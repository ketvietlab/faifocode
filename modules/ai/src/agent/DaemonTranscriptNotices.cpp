#include "agent/DaemonTranscriptNotices.h"
#include "agent/DaemonTranscriptProjection.h"
#include "agent/ProviderDisplay.h"
#include "agent/TranscriptSanitizer.h"
#include <QJsonArray>
#include <cmath>

namespace faifocode::agent_message {
namespace {
QString jobStateLabel(const QString& state) {
    if (state == "completed")
        return QStringLiteral("Completed");
    if (state == "failed")
        return QStringLiteral("Failed");
    if (state == "interrupted")
        return QStringLiteral("Interrupted");
    if (state == "timed_out")
        return QStringLiteral("Timed out");
    if (state == "cancelled")
        return QStringLiteral("Cancelled");
    if (state == "queued")
        return QStringLiteral("Still queued");
    return {};
}

QString jobDuration(qint64 ms) {
    if (ms < 0)
        return {};
    if (ms < 1000)
        return QStringLiteral("<1s");
    const auto seconds = ms / 1000;
    QStringList units;
    if (seconds >= 3600)
        units.append(QString::number(seconds / 3600) + 'h');
    if (const auto minutes = seconds / 60 % 60; minutes > 0)
        units.append(QString::number(minutes) + 'm');
    if (seconds % 60 != 0)
        units.append(QString::number(seconds % 60) + 's');
    return units.join(' ');
}

// A provider's name as the mock writes it: Claude, Codex, Cursor.
QString providerName(const QString& provider) {
    if (provider.isEmpty())
        return QStringLiteral("another provider");
    if (provider == QStringLiteral("copilot"))
        return QStringLiteral("GitHub Copilot");
    return provider_display::name(provider);
}
// ADR 0114: what FaifoEngine journaled before it kept passing checkout delays out of the
// conversation: a busy repository, a checkout in use and a remote it could not fetch, each while
// the leader's turn still ran. Newer rows ask for somebody's attention and say so.
bool passingCheckoutDelay(const QJsonObject& data) {
    if (!data.value("turn_runs").toBool() || data.value("needs_attention").toBool())
        return false;
    const QString reason = data.value("reason").toString();
    return reason.startsWith("Another Git command is writing to the repository") ||
           reason.startsWith("Could not fetch origin/") ||
           reason.startsWith("A turn or background job works in the checkout");
}
// What retention reduced in a turn, as the mock's note: "This turn is older than 30 days:
// 38 commands and 12 tool results were reduced to their summaries (1.2 MB)."
QString trimmedDetailText(const QJsonObject& trimmed) {
    QStringList kinds;
    qint64 total = 0;
    const auto count = [&](const char* key, const char* one, const char* many) {
        const auto value = trimmed.value(QLatin1String(key)).toInteger();
        if (value <= 0)
            return;
        total += value;
        kinds.append(value == 1 ? QStringLiteral("1 ") + QLatin1String(one)
                                : QStringLiteral("%1 ").arg(value) + QLatin1String(many));
    };
    count("commands", "command", "commands");
    count("diffs", "file diff", "file diffs");
    count("tool_results", "tool result", "tool results");
    count("tool_inputs", "tool input", "tool inputs");
    count("thoughts", "thought", "thoughts");
    if (kinds.isEmpty())
        return {};
    QString list = kinds.takeLast();
    if (!kinds.isEmpty())
        list = kinds.join(QStringLiteral(", ")) + QStringLiteral(" and ") + list;
    const auto days = trimmed.value("older_than_days").toInteger();
    QString text = days > 0 ? QStringLiteral("This turn is older than %1 %2: ")
                                  .arg(days)
                                  .arg(days == 1 ? QStringLiteral("day") : QStringLiteral("days"))
                            : QStringLiteral("To save space, ");
    text += list + (total == 1 ? QStringLiteral(" was reduced to its summary")
                               : QStringLiteral(" were reduced to their summaries"));
    const auto bytes = trimmed.value("bytes").toInteger();
    if (bytes >= 1024 * 1024)
        text += QStringLiteral(" (%1 MB)").arg(double(bytes) / (1024 * 1024), 0, 'f', 1);
    else if (bytes >= 1024)
        text += QStringLiteral(" (%1 KB)").arg((bytes + 512) / 1024);
    return text + QLatin1Char('.');
}
} // namespace

QString backgroundTaskResultHeading(const QJsonObject& result) {
    auto title = TranscriptSanitizer::text(result.value("title").toString().simplified());
    if (title.isEmpty())
        title = QStringLiteral("Background task");
    const auto state = result.value("state").toString();
    const auto label = jobStateLabel(state);
    if (!label.isEmpty())
        title += QStringLiteral(" · ") + label;
    if (state != "queued") {
        const auto duration = jobDuration(result.value("duration_ms").toInteger(-1));
        if (!duration.isEmpty())
            title += QStringLiteral(" · ") + duration;
    }
    return title;
}

QVariantMap backgroundTaskWakeNotice(const QJsonObject& data, const QString& itemId) {
    // ADR 0139: a compaction is a notice in the transcript, also the one the user asked for.
    const QString compaction = data.value("compaction").toString();
    if (compaction == "idle" || compaction == "post_turn" || compaction == "manual") {
        auto entry =
            providerNoticeMessage(data.value("text").toString(), itemId,
                                  compaction == "idle" ? QStringLiteral("Idle compaction")
                                                       : QStringLiteral("Context compaction"));
        entry.insert("eventType", QStringLiteral("compaction.") + compaction);
        return entry;
    }
    const auto kind = data.value("kind");
    const auto taskId = data.value("background_task_id").toString();
    if ((kind != "background_task_completion" && kind != "background_task_notice") ||
        taskId.isEmpty())
        return {};

    auto results = data.value("background_task_results").toArray();
    if (results.isEmpty()) {
        // Legacy rows have no structured result. Only recognize the old daemon's
        // exact state words. Never use its UUID-bearing text as the display title.
        const auto prefix = QStringLiteral("Background task %1: ").arg(taskId);
        const auto text = data.value("text").toString();
        QString state = kind == "background_task_notice" ? QStringLiteral("queued") : QString{};
        if (state.isEmpty() && text.startsWith(prefix)) {
            const auto suffix = text.mid(prefix.size());
            if (!jobStateLabel(suffix).isEmpty())
                state = suffix;
        }
        results.append(QJsonObject{{"task_id", taskId}, {"state", state}});
    }
    QStringList headlines;
    bool failed = false;
    for (const auto& result : results) {
        const auto record = result.toObject();
        headlines.append(backgroundTaskResultHeading(record));
        failed |= record.value("state") == "failed";
    }
    const bool batch = headlines.size() > 1;
    auto entry =
        providerNoticeMessage(batch ? headlines.join('\n') : QString{}, itemId,
                              batch ? QStringLiteral("Background tasks") : headlines.first());
    entry.insert("eventType", "background_task.wake");
    entry.insert("backgroundTaskResults", results.toVariantList());
    entry.insert("status", failed ? QStringLiteral("failed")
                                  : results.first().toObject().value("state").toString());
    return entry;
}

QString sessionEstimateText(const QJsonObject& usage) {
    const auto cost = usage.value("estimatedCostUsd");
    if (!cost.isDouble() || !std::isfinite(cost.toDouble()) || cost.toDouble() < 0)
        return {};
    // The SDK reports a cumulative session estimate, never a per-turn charge.
    return QStringLiteral("Session estimate: $%1 USD").arg(cost.toDouble(), 0, 'f', 4);
}
bool daemonTurnStarts(const QString& type) {
    return type == "user.message" || type == "turn.started";
}

qint64 daemonContextTokens(const QJsonObject& data) {
    return data.value("tokenUsage")
        .toObject()
        .value("last")
        .toObject()
        .value("totalTokens")
        .toInteger(-1);
}

QString turnEndText(const TurnFacts& turn, const QJsonObject& usage) {
    QStringList parts;
    if (turn.durationMs >= 0) {
        const qint64 seconds = (turn.durationMs + 500) / 1000;
        parts.append(seconds < 60     ? QStringLiteral("%1s").arg(seconds)
                     : seconds < 3600 ? QStringLiteral("%1m %2s")
                                            .arg(seconds / 60)
                                            .arg(seconds % 60, 2, 10, QLatin1Char('0'))
                                      : QStringLiteral("%1h %2m")
                                            .arg(seconds / 3600)
                                            .arg(seconds % 3600 / 60, 2, 10, QLatin1Char('0')));
    }
    if (turn.contextTokens > 0)
        parts.append(turn.contextTokens < 1000
                         ? QStringLiteral("%1 context").arg(turn.contextTokens)
                         : QStringLiteral("%1k context").arg((turn.contextTokens + 500) / 1000));
    // The SDK reports a cumulative session estimate, never a per-turn charge, so it says so.
    const auto cost = usage.value("estimatedCostUsd");
    if (cost.isDouble() && std::isfinite(cost.toDouble()) && cost.toDouble() >= 0)
        parts.append(QStringLiteral("$%1 session").arg(cost.toDouble(), 0, 'f', 2));
    if (turn.stoppedByUser)
        parts.append(QStringLiteral("stopped by you"));
    return parts.join(QStringLiteral(" · "));
}
QVariantMap daemonEventNotice(const QString& type, const QJsonObject& data, const QString& itemId,
                              const QJsonObject& usage, const TurnFacts& turn) {
    QString title, detail, trimmed, subtype = "event";
    TurnFacts facts = turn;
    QString status = "completed";
    // As the mock words its events (TranscriptFixtures.qml).
    if (type == "session.provider_changed") {
        title = QStringLiteral("Switched from %1 to %2")
                    .arg(providerName(data.value("from").toString()),
                         providerName(data.value("to").toString()));
        detail = "The conversation history comes along";
    } else if (type == "session.configuration_changed") {
        const auto effective = data.value("effective").toObject();
        QString model = effective.value("model").toString();
        const auto effort = effective.value("effort").toString();
        if (!effort.isEmpty())
            model += QStringLiteral(" · ") + effort;
        // The event also follows permission, mode and context window changes; journals from
        // before `changed` existed cannot tell them apart, so they stay neutral.
        const auto changed = data.value("changed").toArray();
        const auto only = [&changed](const char* setting) {
            return changed.size() == 1 && changed.first().toString() == QLatin1String(setting);
        };
        if (changed.contains(QStringLiteral("model")) || changed.contains(QStringLiteral("effort")))
            title = model.isEmpty() ? QStringLiteral("Model changed")
                                    : QStringLiteral("Model changed to ") + model;
        else if (only("execution_policy"))
            title = "Permissions changed";
        else if (only("mode"))
            title = "Mode changed";
        else if (only("compact_window"))
            title = "Context window changed";
        else
            title = "Settings changed";
        if (!data.contains("changed"))
            detail = model;
    } else if (type == "conversation.checkout_blocked") {
        if (passingCheckoutDelay(data))
            return {};
        // A leader whose checkout could not be updated still works in it.
        const bool turnRuns = data.value("turn_runs").toBool();
        title = turnRuns ? "Leader's code copy is behind" : "Leader's code copy is not ready";
        detail = data.value("reason").toString();
        if (turnRuns) {
            // Rows from before FaifoCode 2026-12-28 do not name the branches.
            const QString branch = data.value("branch").toString();
            const QString integration = data.value("integration_branch").toString();
            detail = QStringLiteral("The leader's copy of the code (%1) is behind %2. Its turns "
                                    "still run, on the older code.\n%3")
                         .arg(branch.isEmpty() ? QStringLiteral("its team/<id>/leader branch")
                                               : "branch " + branch,
                              integration.isEmpty() ? QStringLiteral("the integration branch")
                                                    : "branch " + integration,
                              detail);
        }
    } else if (type == "conversation.context_changed") {
        // The journal carries the branch and the folder's name, never the machine path.
        // Journals from before they were recorded only know that the worktree changed.
        const auto branch = data.value("branch").toString();
        const auto folder = data.value("worktree_name").toString();
        title = branch.isEmpty() ? QStringLiteral("Moved to another worktree")
                                 : QStringLiteral("Moved to worktree ") + branch;
        if (!folder.isEmpty())
            detail = QStringLiteral("The agent now works in ") + folder;
    } else if (type == "session.forked") {
        const auto number = data.value("from_conversation_number").toString();
        const auto turn = data.value("through_turn").toInteger();
        title = number.isEmpty() ? QStringLiteral("Forked from another conversation")
                                 : QStringLiteral("Forked from @agent/") + number;
        if (!number.isEmpty() && turn > 0)
            title += QStringLiteral(" at turn %1").arg(turn);
        // The fork's own provider and model, as the mock's "Cursor · Composer 2".
        const auto provider = data.value("provider").toString();
        const auto model = data.value("model").toString();
        detail = provider.isEmpty()
                     ? QStringLiteral("Its history comes along")
                     : providerName(provider) + (model.isEmpty() ? QString{} : " · " + model);
    } else if (type == "task.child_linked") {
        // ADR 0143: the conversation an agent started for a background job, or continued. A
        // fork already begins with its session.forked notice.
        if (data.value("context").toString() == QLatin1String("fork"))
            return {};
        const auto number = data.value("owner_conversation_number").toString();
        const bool continued = data.contains("continues_task_id");
        const QString owner =
            number.isEmpty() ? QStringLiteral("another conversation") : "@agent/" + number;
        title =
            (continued ? QStringLiteral("Continued by ") : QStringLiteral("Started by ")) + owner;
        detail = continued ? QStringLiteral("Its context continues for the next job")
                           : QStringLiteral("A background job with a fresh context");
    } else if (type == "session.context_reset") {
        // T-1: a turn the team started began a fresh native context with the same provider; a
        // provider that cannot resume in another worktree begins one after a move.
        title = "Started a fresh context";
        const QString reason = data.value("reason").toString();
        if (const int closed = data.value("round").toInt();
            reason == QLatin1String("leader_handover") && closed > 0) {
            auto entry = providerNoticeMessage(
                {}, itemId,
                QStringLiteral("Round %1 started. The leader no longer sees the chat above.")
                    .arg(closed + 1));
            entry.insert("subtype", QStringLiteral("roundStart"));
            entry.insert("eventType", type);
            // The closed round, for the card that reads its handover.
            entry.insert("trimmedDetail", QString::number(closed));
            return entry;
        }
        detail =
            (reason == QLatin1String("task_changed") ? QStringLiteral("New task")
             : reason == QLatin1String("worktree_changed")
                 ? QStringLiteral("Moved to another worktree")
             : reason == QLatin1String("context_size") ? QStringLiteral("Context size reached")
             : reason == QLatin1String("leader_handover") || reason == QLatin1String("handover")
                 ? QStringLiteral("Handed over")
             : reason == QLatin1String("cache_cold")
                 ? QStringLiteral("The provider's cache went cold")
                 : QStringLiteral("Turn threshold reached")) +
            QStringLiteral("; the transcript stays readable");
    } else if (type == "session.context_resumed") {
        // ADR 0142: a team member is back on a task it left, and its context for it continues.
        const QString task = data.value("task_id").toString();
        title = task.isEmpty() ? QStringLiteral("Resumed an earlier context")
                               : QStringLiteral("Resumed the context of ") + task;
        detail = QStringLiteral("Back on this task; what it worked on since stays readable");
    } else if (type == "session.renamed") {
        title = "Conversation renamed";
        detail = data.value("title").toString();
    } else if (type == "turn.completed") {
        subtype = "turnEnd";
        status = data.value("status").toString();
        if (status == "failed")
            title = "Turn failed";
        else if (status == "interrupted" || status == "stopped")
            title = "Turn stopped";
        else if (status == "completed")
            title = "Turn completed";
        else
            return {}; // Do not invent success for an unknown provider state.
        facts.stoppedByUser =
            title == "Turn stopped" && data.value("reason").toString() == QLatin1String("user");
        if (data.value("compaction") == "manual") {
            // The command's end alone is no proof that the context shrank.
            if (status == "failed")
                title = "Compaction failed";
            else if (status == "completed")
                title = data.value("compacted").toBool()
                            ? "Context compacted"
                            : "/compact finished without confirming a compaction";
            else
                title = "Compaction stopped";
        }
        detail = turnEndText(facts, usage);
        trimmed = trimmedDetailText(data.value("detail_trimmed").toObject());
    } else if (type == "runtime.error" &&
               (data.value("will_retry").toBool() || data.value("willRetry").toBool())) {
        title = "Reconnecting";
        detail = data.value("message").toString();
        subtype = "reconnecting";
        status = "running";
    } else
        return {};
    auto entry = providerNoticeMessage(TranscriptSanitizer::text(detail), itemId, title);
    entry.insert("subtype", subtype);
    entry.insert("eventType", type);
    entry.insert("status", status);
    // A live end is worded again once the session's cost is known; it keeps the Stop.
    if (facts.stoppedByUser)
        entry.insert("stoppedByUser", true);
    if (!trimmed.isEmpty())
        entry.insert("trimmedDetail", trimmed);
    return entry;
}
} // namespace faifocode::agent_message
