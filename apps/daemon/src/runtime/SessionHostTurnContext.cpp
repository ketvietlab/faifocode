// ADR 2026-12-21: the facts the daemon adds to a turn. Each copy stays in the provider's history,
// so a turn carries only what is true of it; the rules live once in the host instructions
// (agent_messaging::toolInstructions, teamInstructions).
#include "agents/AgentInstructions.h"
#include "runtime/SessionHost.h"
#include "teams/TeamCoordinator.h"

namespace faifocode::daemon {
namespace {

// What `high` keeps of an image: 2048 pixels a side and 2,500 patches of 32 pixels. A smaller
// image is the same at `high` and `original`.
bool scaledAtHighDetail(const int width, const int height) {
    return width > 2048 || height > 2048 || qint64((width + 31) / 32) * ((height + 31) / 32) > 2500;
}

} // namespace

void SessionHost::appendTurnContext(Session& session, QJsonArray& input, const QString& directory,
                                    const bool worktreeMissing) const {
    const auto append = [&input](const QString& text) {
        input.append(QJsonObject{{"type", "text"}, {"text", text}});
    };
    session.turnContextKey =
        QStringLiteral("%1\n%2").arg(session.stored.contextRevision).arg(directory);
    if (session.stored.contextRevision > 1) {
        const bool told = !session.stored.threadId.isEmpty() &&
                          session.toldContextKey ==
                              session.stored.threadId + QLatin1Char('\n') + session.turnContextKey;
        append(agent_messaging::executionContextText(
            {{"worktree_path", directory}, {"context_revision", session.stored.contextRevision}},
            !told));
    }
    if (worktreeMissing)
        append(QStringLiteral("FaifoCode: this conversation's worktree %1 is missing or now "
                              "holds another repository, so this turn runs in %2. If you "
                              "recreate a worktree for this work, FaifoCode moves the "
                              "conversation to it after the turn.")
                   .arg(session.stored.worktreePath, directory));
    const auto* team = leaderIntegrationTeam(session.stored.id);
    if (!team)
        return;
    if (const auto* round = team->activePlanningRound())
        append(QStringLiteral("Managed Planning round %1, revision %2. Your checkout is %3. Use "
                              "team_planning_write for %4. Include the returned plan_link in your "
                              "chat reply after presenting. Use team_get for current scope and PR "
                              "state. Do not create or assign implementation tasks before the "
                              "verified merge. This turn is read-only outside the plan tool.")
                   .arg(round->id)
                   .arg(round->revision)
                   .arg(round->branch(team->id), round->path()));
    else if (team->planningDocument)
        append(teams::TeamCoordinator::planningTurnNote(*team));
    if (const auto note = leaderCheckoutNote(session); !note.isEmpty())
        append(note);
}

void SessionHost::prepareLeaderImages(const Session& session, QJsonArray& input,
                                      const QJsonArray& references) const {
    // Codex keeps every image of a thread in its history, at `original` unless told otherwise.
    // Claude and the ACP providers take no detail and scale images themselves.
    if (session.stored.adapter != QStringLiteral("codex") ||
        teamMembership(session.stored.id).value(QStringLiteral("role")).toString() !=
            teams::role::leader)
        return;
    static const QStringList details{QStringLiteral("auto"), QStringLiteral("low"),
                                     QStringLiteral("high"), QStringLiteral("original")};
    const QString key = QStringLiteral("detail");
    QStringList sent;
    for (qsizetype index = 0; index < input.size(); ++index) {
        QJsonObject block = input.at(index).toObject();
        const QString type = block.value(QStringLiteral("type")).toString();
        if (type != QStringLiteral("localImage") && type != QStringLiteral("image"))
            continue;
        // The sender's own choice stands.
        if (!details.contains(block.value(key).toString())) {
            block.insert(key, QStringLiteral("high"));
            input[index] = block;
        }
        sent << block.value(key).toString();
    }
    QStringList originals;
    for (qsizetype index = 0; index < references.size(); ++index) {
        const QJsonObject reference = references.at(index).toObject();
        // Not every image has a reference; one that cannot be matched is named, never skipped.
        if (sent.size() == references.size() && sent.at(index) == QStringLiteral("original"))
            continue;
        const int width = reference.value(QStringLiteral("width")).toInt();
        const int height = reference.value(QStringLiteral("height")).toInt();
        const QString path = mediaStore_.path(reference);
        if (path.isEmpty() || !scaledAtHighDetail(width, height))
            continue;
        originals << QStringLiteral("image %1 (%2x%3): %4")
                         .arg(index + 1)
                         .arg(width)
                         .arg(height)
                         .arg(path);
    }
    if (!originals.isEmpty())
        input.append(QJsonObject{
            {"type", "text"},
            {"text", QStringLiteral("FaifoCode sent these images scaled down. Only when a detail "
                                    "is too small to read, open the original with your image "
                                    "tool at original detail: ") +
                         originals.join(QStringLiteral("; "))}});
}

void SessionHost::noteTurnContextTold(Session& session, const QJsonObject& completion) {
    const QString status = completion.value("status").toString();
    const bool succeeded = status.isEmpty() || status == "completed" || status == "ready";
    // A compaction may have dropped the notice, and a failed turn may never have carried it.
    session.toldContextKey =
        succeeded && !session.turnContextKey.isEmpty() && !session.stored.threadId.isEmpty() &&
                session.compactionSource.isEmpty() && !session.nativeCompactedThisTurn
            ? session.stored.threadId + QLatin1Char('\n') + session.turnContextKey
            : QString{};
    session.turnContextKey.clear();
}

} // namespace faifocode::daemon
