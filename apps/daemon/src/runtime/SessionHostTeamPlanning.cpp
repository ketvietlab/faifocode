#include "runtime/SessionHost.h"

#include "runtime/TeamGit.h"

#include <QCryptographicHash>
#include <QPointer>

namespace faifocode::daemon {
namespace {

QJsonObject refused(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QJsonObject written(const QString& round, const QString& commit, const qint64 revision) {
    return {{"ok", true}, {"round_id", round}, {"commit", commit}, {"revision", revision}};
}

} // namespace

void SessionHost::writePlanningArtifact(const QString& sessionId, const qint64 generation,
                                        const QJsonObject& payload, CommandCallback done) {
    const auto conversation = sessions_.constFind(sessionId);
    const auto* team = teams_ ? teams_->teamOf(sessionId) : nullptr;
    const auto* member = team ? team->member(sessionId) : nullptr;
    if (conversation == sessions_.cend() || conversation->stored.generation != generation ||
        !member || member->role != teams::role::leader) {
        done(refused("forbidden", "Only the authenticated team leader writes the plan."));
        return;
    }
    const auto roundId = payload.value("round_id").toString();
    const auto revision = payload.value("expected_revision").toInteger(-1);
    const auto request = payload.value("request_id").toString();
    const auto markdown = payload.value("markdown").toString();
    if (payload.size() != 4 || roundId.isEmpty() || revision < 0 || request.isEmpty() ||
        request.size() > 128 || request.trimmed() != request ||
        !payload.value("markdown").isString()) {
        done(refused("invalid_payload",
                     "Supply the round, exact revision, request ID and Markdown."));
        return;
    }
    if (const auto error = team_git::planningMarkdownError(markdown); !error.isEmpty()) {
        done(refused("invalid_payload", error));
        return;
    }
    const auto fingerprint = QString::fromLatin1(
        QCryptographicHash::hash(markdown.toUtf8(), QCryptographicHash::Sha256).toHex());
    for (const auto& round : team->planningRounds) {
        if (round.id != roundId)
            continue;
        for (const auto& item : round.writeReceipts) {
            const auto receipt = item.toObject();
            if (receipt.value("request_id") != request || receipt.value("actor") != sessionId)
                continue;
            if (receipt.value("fingerprint") != fingerprint ||
                receipt.value("expected_revision").toInteger(-1) != revision)
                done(refused("planning_conflict", "The request ID was already used."));
            else
                done(written(roundId, receipt.value("commit").toString(),
                             receipt.value("revision").toInteger()));
            return;
        }
        break;
    }
    const auto* round = team->activePlanningRound();
    if (!round || round->id != roundId || round->revision != revision) {
        done(refused("stale_revision", "The Planning round or revision changed."));
        return;
    }
    if (round->state == teams::planning::State::merging || round->worktree.isEmpty() ||
        conversation->stored.worktreePath != round->worktree ||
        planningWrites_.contains(team->id)) {
        done(refused("planning_conflict",
                     "Wait for the registered Planning checkout or pending write."));
        return;
    }
    const auto occupants = conversationsIn(round->worktree);
    for (const auto& occupant : occupants)
        if (occupant.sessionId != sessionId) {
            done(refused("planning_conflict", "Another conversation uses the Planning checkout."));
            return;
        }
    const teams::Team scope{.id = team->id,
                            .repository = team->repository,
                            .integrationBranch = team->integrationBranch};
    const QJsonObject receipt{{"actor", sessionId},
                              {"request_id", request},
                              {"fingerprint", fingerprint},
                              {"expected_revision", revision}};
    planningWrites_.insert(scope.id);
    teamGit_.start([guard = QPointer<SessionHost>(this), scope, round = *round, markdown, sessionId,
                    generation, receipt, done = std::move(done)] {
        const auto artifact = team_git::writePlanningArtifact(scope, round, markdown);
        QMetaObject::invokeMethod(
            guard,
            [guard, teamId = scope.id, round, artifact, sessionId, generation, receipt, done] {
                if (!guard)
                    return;
                guard->planningWrites_.remove(teamId);
                const auto caller = guard->sessions_.constFind(sessionId);
                if (caller == guard->sessions_.cend() || caller->stored.generation != generation) {
                    done(refused("forbidden", "The authoring session expired."));
                    return;
                }
                if (!artifact.error.isEmpty()) {
                    done(refused("planning_checkout_blocked", artifact.error));
                    return;
                }
                if (const auto failed = guard->teams_->recordPlanningWrite(
                        teamId, sessionId, round.id, round.revision, artifact.commit, receipt)) {
                    done(refused(failed->code, failed->message));
                    return;
                }
                done(written(round.id, artifact.commit,
                             round.revision + (round.commit != artifact.commit ? 1 : 0)));
            },
            Qt::QueuedConnection);
    });
}

} // namespace faifocode::daemon
