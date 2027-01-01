// ADR 2026-12-21: the facts the daemon adds to a turn. Each copy stays in the provider's history,
// so a turn carries only what is true of it; the rules live once in the host instructions
// (agent_messaging::toolInstructions, teamInstructions).
#include "agents/AgentInstructions.h"
#include "runtime/SessionHost.h"

#include "agents/ReviewIntegrity.h"
#include "runtime/TeamGit.h"
#include "teams/TeamCoordinator.h"

#include <QDateTime>

#include <algorithm>

namespace faifocode::daemon {
namespace {

// What `high` keeps of an image: 2048 pixels a side and 2,500 patches of 32 pixels. A smaller
// image is the same at `high` and `original`.
bool scaledAtHighDetail(const int width, const int height) {
    return width > 2048 || height > 2048 || qint64((width + 31) / 32) * ((height + 31) / 32) > 2500;
}

QString ago(const QDateTime& time) {
    const qint64 seconds = std::max<qint64>(0, time.secsTo(QDateTime::currentDateTimeUtc()));
    if (seconds < 120)
        return QStringLiteral("%1 seconds ago").arg(seconds);
    return seconds < 120 * 60 ? QStringLiteral("%1 minutes ago").arg(seconds / 60)
                              : QStringLiteral("%1 hours ago").arg(seconds / 3600);
}

} // namespace

QString SessionHost::leaderCheckoutNote(const Session& session) const {
    if (session.leaderCheckoutUnsynced.isEmpty()) {
        // The turn did not wait for the remote, so it is told how old its integration is.
        const auto* team = leaderIntegrationTeam(session.stored.id);
        if (!team || !session.leaderCheckoutFollowsOrigin)
            return {};
        const auto fetched =
            team_git::integrationFreshness(team->repository, team->integrationBranch).current;
        // A fetch from before the user's message may miss the merge the message is about.
        if (session.leaderTurnAsked.isValid() ? fetched >= session.leaderTurnAsked
                                              : team_git::recentlyFetched(fetched))
            return {};
        return QStringLiteral(
                   "FaifoCode: your checkout has origin/%1 as fetched %2. FaifoEngine fetches in "
                   "the background, and newer commits reach your checkout before a later turn. If "
                   "this turn depends on a newer merge, run git fetch and read origin/%1.")
            .arg(team->integrationBranch, fetched.isValid()
                                              ? ago(fetched)
                                              : QStringLiteral("before FaifoEngine last started"));
    }
    if (session.leaderCheckoutUpdateWaits)
        return QStringLiteral("FaifoCode: your checkout was not updated to the integration "
                              "branch: %1 This turn runs on the commits it already has, and a "
                              "later turn updates it.")
            .arg(session.leaderCheckoutUnsynced);
    if (const auto* team = teams_ ? teams_->teamOf(session.stored.id) : nullptr;
        team && team->planningDocument)
        return QStringLiteral(
                   "FaifoCode: your checkout was not updated to the integration branch: %1 It is "
                   "the team's copy of that branch and must stay clean. Plans go in a plan pull "
                   "request while planning is open, and code changes go through tasks: remove "
                   "such files from your checkout.")
            .arg(session.leaderCheckoutUnsynced);
    return QStringLiteral(
               "FaifoCode: your checkout was not updated to the integration branch: %1 It is the "
               "team's copy of that branch and must stay clean. Keep plans and notes in the team "
               "plan (team_plan_write) and route code changes through tasks, then remove such "
               "files from your checkout.")
        .arg(session.leaderCheckoutUnsynced);
}

QString SessionHost::repositoryFactsDeliveryStatus() const {
    return repositoryPrefixEvidenceSource_ ? QStringLiteral("requires_verified_turn")
                                           : QStringLiteral("unverified_codex_envelope");
}

prefix_memory::RepositoryPrefixTarget
SessionHost::repositoryPrefixTarget(const Session& session) const {
    QString role = teamMembership(session.stored.id).value(QStringLiteral("role")).toString();
    if (role.isEmpty())
        role = QStringLiteral("chat");
    const auto* team = teams_ ? teams_->teamOf(session.stored.id) : nullptr;
    const auto* review = team ? team->reviewSlot(session.stored.id) : nullptr;
    const auto* plan = team ? team->activePlanningRound() : nullptr;
    const bool reviewingPlan = plan && plan->reviewer == session.stored.id &&
                               plan->state == teams::planning::State::waitingReview;
    const QString request = reviewingPlan ? plan->reviewRequest
                            : review      ? review->message
                                          : QString{};
    const auto scope =
        request.isEmpty() ? std::nullopt : teamReviewScope(session.stored.id, request);
    return {.conversation = session.stored.id,
            .thread = session.stored.threadId,
            .checkout = executionDirectory(session),
            .role = role,
            .reviewCheckout = scope ? scope->worktree : QString{},
            .reviewHead = scope ? scope->taskHead : QString{},
            .review = role == QStringLiteral("reviewer") || reviewingPlan || scope.has_value(),
            .context = session.stored.contextRevision,
            .turn = session.stored.currentTurnSequence,
            .generation = session.stored.generation,
            .cursor = session.submittedSourceCursor};
}

std::optional<prefix_memory::RepositoryPrefixEvidence>
SessionHost::repositoryPrefixEvidence(const prefix_memory::RepositoryPrefixTarget& target,
                                      const QJsonObject& params) const {
    if (!repositoryPrefixEvidenceSource_ || target.thread.isEmpty())
        return {};
    return repositoryPrefixEvidenceSource_(target, params);
}

QString SessionHost::checkRepositoryTransfer(const StoredSession& session) const {
    const auto floor = journal_->contextFloor(session.id, session.generation);
    return repositoryPrefixDelivery_.checkTransfer(session.id, session.generation,
                                                   floor ? floor->cursor : 0);
}

QString SessionHost::checkRepositoryHistory(const Session& session, const QJsonObject& params) {
    const auto target = repositoryPrefixTarget(session);
    const auto evidence =
        session.stored.adapter == QStringLiteral("codex") || session.stored.adapter.isEmpty()
            ? repositoryPrefixEvidence(target, params)
            : std::nullopt;
    const auto recall = pendingPrivateRecall_.constFind(target.conversation);
    return repositoryPrefixDelivery_.checkHistory(
        target, evidence,
        recall != pendingPrivateRecall_.cend() &&
            verifyPrivateRecallHistory(*recall, target, evidence));
}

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
                                      const QHash<QString, QJsonObject>& storedImages) const {
    // Codex keeps every image of a thread in its history, at `original` unless told otherwise.
    // Claude and the ACP providers take no detail and scale images themselves.
    if (session.stored.adapter != QStringLiteral("codex") ||
        teamMembership(session.stored.id).value(QStringLiteral("role")).toString() !=
            teams::role::leader)
        return;
    static const QStringList details{QStringLiteral("auto"), QStringLiteral("low"),
                                     QStringLiteral("high"), QStringLiteral("original")};
    const QString key = QStringLiteral("detail");
    int number = 0;
    QStringList originals;
    for (qsizetype index = 0; index < input.size(); ++index) {
        QJsonObject block = input.at(index).toObject();
        const QString type = block.value(QStringLiteral("type")).toString();
        if (type != QStringLiteral("localImage") && type != QStringLiteral("image"))
            continue;
        ++number;
        // An inline image, or one the store did not take, has no original to go back to.
        const QJsonObject reference =
            storedImages.value(block.value(QStringLiteral("path")).toString());
        const int width = reference.value(QStringLiteral("width")).toInt();
        const int height = reference.value(QStringLiteral("height")).toInt();
        const QString path = width > 0 && height > 0 ? mediaStore_.path(reference) : QString{};
        // The sender's own choice stands.
        if (!details.contains(block.value(key).toString())) {
            block.insert(key, path.isEmpty() ? QStringLiteral("original") : QStringLiteral("high"));
            input[index] = block;
        }
        if (path.isEmpty() || block.value(key).toString() == QStringLiteral("original") ||
            !scaledAtHighDetail(width, height))
            continue;
        originals
            << QStringLiteral("image %1 (%2x%3): %4").arg(number).arg(width).arg(height).arg(path);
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
