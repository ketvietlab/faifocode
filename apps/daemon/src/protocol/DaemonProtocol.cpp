#include "protocol/DaemonProtocol.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QUuid>

#include <algorithm>

namespace faifocode::daemon::protocol {

ValidationResult validateEnvelope(const QJsonObject& envelope) {
    const QJsonValue version = envelope.value(QStringLiteral("protocol_version"));
    if (!version.isDouble() || version.toInt(-1) != currentVersion) {
        return {false, QStringLiteral("unsupported_protocol"),
                QStringLiteral("The protocol version is not supported.")};
    }
    const QString messageId = envelope.value(QStringLiteral("message_id")).toString();
    if (messageId.isEmpty() || messageId.size() > 128) {
        return {false, QStringLiteral("invalid_message_id"),
                QStringLiteral("message_id must contain between 1 and 128 characters.")};
    }
    const QString messageType = envelope.value(QStringLiteral("message_type")).toString();
    if (messageType.isEmpty() || messageType.size() > 128) {
        return {false, QStringLiteral("invalid_message_type"),
                QStringLiteral("message_type must contain between 1 and 128 characters.")};
    }
    if (!envelope.value(QStringLiteral("sent_at")).isString()) {
        return {false, QStringLiteral("invalid_sent_at"),
                QStringLiteral("sent_at must be an ISO-8601 string.")};
    }
    if (!envelope.value(QStringLiteral("payload")).isObject()) {
        return {false, QStringLiteral("invalid_payload"),
                QStringLiteral("payload must be a JSON object.")};
    }
    return {true, {}, {}};
}

QByteArray encodeFrame(const QJsonObject& envelope) {
    const QByteArray payload = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
    QByteArray frame(4, Qt::Uninitialized);
    const quint32 size = static_cast<quint32>(payload.size());
    frame[0] = static_cast<char>((size >> 24U) & 0xffU);
    frame[1] = static_cast<char>((size >> 16U) & 0xffU);
    frame[2] = static_cast<char>((size >> 8U) & 0xffU);
    frame[3] = static_cast<char>(size & 0xffU);
    frame.append(payload);
    return frame;
}

QByteArray encodeAnswer(QJsonObject envelope, const std::chrono::milliseconds clock) {
    const QString key = QStringLiteral("clock_ms");
    envelope.insert(key, qint64(clock.count()));
    const QByteArray frame = encodeFrame(envelope);
    if (frame.size() <= maximumFrameBytes + 4)
        return frame;
    envelope.remove(key);
    return encodeFrame(envelope);
}

QJsonObject response(const QJsonObject& request, const QJsonObject& payload) {
    return {
        {QStringLiteral("protocol_version"), currentVersion},
        {QStringLiteral("message_id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
        {QStringLiteral("message_type"),
         request.value(QStringLiteral("message_type")).toString() + QStringLiteral(".result")},
        {QStringLiteral("correlation_id"), request.value(QStringLiteral("message_id")).toString()},
        {QStringLiteral("sent_at"), timestamp()},
        {QStringLiteral("payload"), payload}};
}

QJsonObject failure(const QJsonObject& request, const QString& code, const QString& message) {
    return response(request, {{QStringLiteral("ok"), false},
                              {QStringLiteral("error_code"), code},
                              {QStringLiteral("error_message"), message}});
}

QJsonObject oversizedReplacement(const QJsonObject& envelope, const qsizetype bytes) {
    QJsonObject replacement = envelope;
    const QJsonObject payload = envelope.value(QStringLiteral("payload")).toObject();
    if (envelope.contains(QStringLiteral("correlation_id"))) {
        replacement.insert(
            QStringLiteral("payload"),
            QJsonObject{{QStringLiteral("ok"), false},
                        {QStringLiteral("error_code"), QStringLiteral("response_too_large")},
                        {QStringLiteral("error_message"),
                         QStringLiteral("The answer is too large for one message.")},
                        {QStringLiteral("bytes"), bytes}});
        return replacement;
    }
    QJsonObject slim{{QStringLiteral("truncated"), true}, {QStringLiteral("bytes"), bytes}};
    for (auto it = payload.begin(); it != payload.end(); ++it)
        if (!it->isObject() && !it->isArray() && (!it->isString() || it->toString().size() <= 256))
            slim.insert(it.key(), *it);
    // team.changed carries the whole team; its id and revision are what a client refetches.
    const QJsonObject team = payload.value(QStringLiteral("team")).toObject();
    if (!team.isEmpty()) {
        slim.insert(QStringLiteral("team_id"), team.value(QStringLiteral("id")));
        slim.insert(QStringLiteral("revision"), team.value(QStringLiteral("revision")));
    }
    replacement.insert(QStringLiteral("payload"), slim);
    return replacement;
}

int negotiatedMinor(const QJsonObject& helloPayload) {
    const int client = helloPayload.value(QStringLiteral("protocol_minor")).toInt(0);
    return std::clamp(client, 0, currentMinor);
}

QJsonArray features(const int minor) {
    // Minor 0 predates negotiation; its clients read the older per-response version fields.
    if (minor < 1)
        return {};
    return {QStringLiteral("provider.claude.credentials/1"),
            // daemon.hello carries host_key_fingerprint, the ADR 0119 machine id.
            QStringLiteral("daemon.host_identity/1"), QStringLiteral("provider.runtime_status"),
            QStringLiteral("session.fork"), QStringLiteral("transcript.large_event/1"),
            QStringLiteral("transcript.window/1"), QStringLiteral("transcript.activity_groups/1"),
            QStringLiteral("session.tasks/1"), QStringLiteral("session.tombstones/1"),
            QStringLiteral("session.catalog_live/1"), QStringLiteral("session.catalog_pages/1"),
            QStringLiteral("session.compact_window/1"), QStringLiteral("session.compact/1"),
            QStringLiteral("session.handover/1"),
            QStringLiteral("agents.messaging/1"), QStringLiteral("session.archive/1"),
            QStringLiteral("session.tags/1"), QStringLiteral("tags.catalog/1"),
            QStringLiteral("session.work_report/1"), QStringLiteral("session.awaiting_reply/1"),
            QStringLiteral("session.decision_reply/1"), QStringLiteral("session.open_question/1"),
            QStringLiteral("teams/1"), QStringLiteral("teams.tasks/1"),
            QStringLiteral("teams.summary/1"), QStringLiteral("teams.settings/1"),
            QStringLiteral("teams.storage/1"), QStringLiteral("teams.cleanup/1"),
            QStringLiteral("schedules/1"), QStringLiteral("teams.planning/1"),
            QStringLiteral("teams.plan_document/1"), QStringLiteral("teams.planning_pr/1"),
            QStringLiteral("teams.planning_sdd/1"), QStringLiteral("teams.planning_sdd/2"),
            QStringLiteral("teams.sdd_follow_up/1"), QStringLiteral("teams.planning_view/1"),
            // The leader can offer a plan review and `plan_reviews` says how it went.
            QStringLiteral("teams.plan_review/1"),
            // team.create and team.update take the context limits by role (ADR 0114 §11).
            QStringLiteral("teams.context_limits/1"),
            // The leader's context limit is off while the team is planning (ADR 0114 §11).
            QStringLiteral("teams.leader_limit_after_planning/1"),
            // team.create and team.update take max_rounds 0, Unlimited review passes.
            QStringLiteral("teams.review_unlimited/1"),
            // team.refresh and the rounds it closes (ADR 2026-12-28).
            QStringLiteral("teams.refresh/1"), QStringLiteral("teams.leader_handover/1"),
            QStringLiteral("teams.refresh_handover/1"), QStringLiteral("teams.refresh_worktrees/1"),
            // team.create and team.update take leader_handover_tokens.
            QStringLiteral("teams.leader_handover_limit/1"),
            QStringLiteral("workspace.repository_remove/1"),
            // team.delete takes delete_conversations: the engine stops the members' work and
            // deletes their conversations with the team (T-69).
            QStringLiteral("teams.delete_conversations/1"),
            // team.worktrees.list reads what the team's worktrees hold; team.delete takes the
            // ones to remove, as {path, mark} (T-69).
            QStringLiteral("teams.delete_worktrees/1"),
            // ADR 0144 phase 3: fs.list, fs.stat, fs.read, fs.write, fs.rename, fs.remove and
            // fs.mkdir for the owner's machine window.
            QStringLiteral("fs/1"), QStringLiteral("git/1"),
            // Files past one frame: fs.read_part and fs.write_begin/_part/_commit/_abort.
            QStringLiteral("fs.parts/1"),
            // fs.watch and fs.unwatch, with the fs.changed and fs.watch.state notices.
            QStringLiteral("fs.watch/1"),
            // fs.find_bundles, fs.list_bundle and fs.read_bundle for that window's Atlas.
            QStringLiteral("fs.bundles/1"),
            // git.branches and git.worktree.add; git.discard and the revisions it checks.
            QStringLiteral("git.worktrees/1"), QStringLiteral("git.discard/1"),
            // Answers carry clock_ms, git.* takes sent_clock_ms, and daemon.clock is answered.
            QStringLiteral("git.sent_clock/1"),
            // Requests that change files take timeout_ms and sent_clock_ms as well.
            QStringLiteral("fs.sent_clock/1"),
            // search.start, search.next and search.cancel for that window's Search and Quick Open.
            QStringLiteral("search/1"), QStringLiteral("transport.oversized/1")};
}

QString timestamp() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }

} // namespace faifocode::daemon::protocol
