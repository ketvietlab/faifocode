#include "agent/TranscriptNormalizer.h"

#include "agent/AgentMessageFormatter.h"
#include "agent/DaemonTranscriptProjection.h"
#include "agent/McpToolResultMedia.h"
#include "agent/TranscriptStepItems.h"

#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>

namespace faifocode {

TranscriptEvent ActivityNormalizer::normalize(const QJsonObject& item,
                                              const TranscriptPhase lifecycle,
                                              const Context& context) {
    const QString rawType = item.value(QStringLiteral("type")).toString();
    const QString itemId = item.value(QStringLiteral("id")).toString();
    QVariantMap presentation;
    bool visible = true;

    if (rawType == QStringLiteral("userMessage") ||
        rawType == QStringLiteral("daemonUserMessage")) {
        QString textValue = item.value(QStringLiteral("text")).toString();
        QVariantList images;
        for (const auto& value : item.value(QStringLiteral("content")).toArray()) {
            const auto content = value.toObject();
            textValue += content.value(QStringLiteral("text")).toString();
            if (context.machine == mcp_media::Machine::Other) {
                // Its attachments come as media references; a path here names no file of ours.
                continue;
            }
            if (content.value(QStringLiteral("type")) == QStringLiteral("localImage"))
                images.append(QUrl::fromLocalFile(content.value(QStringLiteral("path")).toString())
                                  .toString());
            else if (content.value(QStringLiteral("type")) == QStringLiteral("image"))
                images.append(
                    TranscriptSanitizer::url(content.value(QStringLiteral("url")).toString()));
        }
        // A daemon user.message carries the images it was sent with as media references.
        images.append(mcp_media::messageImages(item.value(QStringLiteral("images")).toArray(),
                                               context.machine));
        presentation = agent_message::message(QStringLiteral("user"), textValue,
                                              QStringLiteral("You"), {}, itemId);
        presentation.insert(QStringLiteral("category"), QStringLiteral("user"));
        presentation.insert(QStringLiteral("eventType"), item.value("eventType") == "turn.steered"
                                                             ? QStringLiteral("turn.steered")
                                                             : QStringLiteral("user.message"));
        presentation.insert(QStringLiteral("title"), QStringLiteral("You"));
        presentation.insert(QStringLiteral("timestamp"),
                            item.value(QStringLiteral("timestamp")).toString());
        presentation.insert(QStringLiteral("images"), images);
        agent_message::markAgentOrigin(presentation,
                                       item.value(QStringLiteral("agentMessages")).toArray());
    } else if (rawType == QStringLiteral("agentMessage")) {
        const QString messagePhase = item.value(QStringLiteral("phase")).toString();
        visible = messagePhase == QStringLiteral("final_answer") ||
                  messagePhase == QStringLiteral("commentary") || messagePhase.isEmpty();
        presentation =
            agent_message::assistantFinalMessage(item, lifecycle == TranscriptPhase::Completed);
        if (messagePhase == QStringLiteral("commentary")) {
            presentation.insert(QStringLiteral("eventType"),
                                QStringLiteral("assistant.commentary"));
            presentation.insert(QStringLiteral("title"), QStringLiteral("Update"));
        }
    } else if (rawType == QStringLiteral("reasoning")) {
        // The mock's "Thought · 14 s" step: that the agent thought, never what it thought.
        const bool completed = lifecycle == TranscriptPhase::Completed;
        presentation = agent_message::message(QStringLiteral("tool"), {}, {}, {}, itemId);
        presentation.insert(QStringLiteral("category"), QStringLiteral("activity"));
        presentation.insert(QStringLiteral("eventType"), QStringLiteral("assistant.reasoning"));
        presentation.insert(QStringLiteral("subtype"), QStringLiteral("thought"));
        presentation.insert(QStringLiteral("title"),
                            completed ? QStringLiteral("Thought") : QStringLiteral("Thinking"));
        presentation.insert(QStringLiteral("status"),
                            completed ? QStringLiteral("completed") : QStringLiteral("running"));
        presentation.insert(QStringLiteral("running"), !completed);
    } else {
        presentation = agent_message::activityMessage(item, lifecycle == TranscriptPhase::Completed,
                                                      context.machine);
    }

    TranscriptIdentity identity{context.sessionId, context.generation, context.turnId, itemId,
                                context.attempt,   context.sequence};
    TranscriptEvent event = TranscriptEvent::fromVariantMap(presentation, identity, rawType);
    if (event.eventType.startsWith(QStringLiteral("system.")))
        event.category = TranscriptCategory::System;
    event.phase = lifecycle;
    const QString sourceStatus = item.value(QStringLiteral("status")).toString();
    if (sourceStatus == QStringLiteral("failed") ||
        (lifecycle == TranscriptPhase::Completed &&
         item.value(QStringLiteral("result")).toObject().value(QStringLiteral("isError")).toBool()))
        event.phase = TranscriptPhase::Failed;
    else if (sourceStatus == QStringLiteral("interrupted") ||
             sourceStatus == QStringLiteral("cancelled"))
        event.phase = TranscriptPhase::Interrupted;
    event.visible = visible;
    // A thought's text is never part of the transcript, its copy or its details.
    // A Claude edit keeps the fileChange it reads as, so its diff opens as a Codex edit's does.
    if (rawType != QStringLiteral("reasoning")) {
        const QJsonObject edit = agent_message::claudeFileChangeItem(item);
        event.sanitizedPayload =
            TranscriptSanitizer::json(edit.isEmpty() ? item : edit).toObject().toVariantMap();
    }
    return event;
}

QList<TranscriptEvent> ActivityNormalizer::normalizeTurn(const QJsonObject& turn,
                                                         const Context& context) {
    QList<TranscriptEvent> result;
    Context itemContext = context;
    itemContext.turnId = turn.value(QStringLiteral("id")).toString();
    const auto items = turn.value(QStringLiteral("items")).toArray();

    QString selectedLegacyAgent;
    bool hasExplicitFinal = false;
    for (const auto& itemValue : items) {
        const auto item = itemValue.toObject();
        if (item.value(QStringLiteral("type")) != QStringLiteral("agentMessage"))
            continue;
        const QString phase = item.value(QStringLiteral("phase")).toString();
        if (phase == QStringLiteral("final_answer"))
            hasExplicitFinal = true;
        else if (phase != QStringLiteral("commentary"))
            selectedLegacyAgent = item.value(QStringLiteral("id")).toString();
    }

    qint64 ordinal = 0;
    for (const auto& itemValue : items) {
        const auto item = itemValue.toObject();
        itemContext.sequence = context.sequence + ordinal++;
        TranscriptEvent event = normalize(item, TranscriptPhase::Completed, itemContext);
        if (event.rawType == QStringLiteral("agentMessage") && !event.visible &&
            !hasExplicitFinal &&
            item.value(QStringLiteral("phase")).toString() != QStringLiteral("commentary") &&
            event.identity.itemId == selectedLegacyAgent) {
            event.visible = true;
            event.category = TranscriptCategory::Final;
            event.eventType = QStringLiteral("assistant.final");
        }
        result.append(std::move(event));
    }
    return result;
}

QSet<QString> ActivityNormalizer::registeredRawTypes() {
    return {QStringLiteral("userMessage"),      QStringLiteral("daemonUserMessage"),
            QStringLiteral("agentMessage"),     QStringLiteral("reasoning"),
            QStringLiteral("commandExecution"), QStringLiteral("fileChange"),
            QStringLiteral("webSearch"),        QStringLiteral("imageView"),
            QStringLiteral("imageGeneration"),  QStringLiteral("mcpToolCall"),
            QStringLiteral("dynamicToolCall"),  QStringLiteral("collabAgentToolCall"),
            QStringLiteral("subAgentActivity"), QStringLiteral("sleep"),
            QStringLiteral("contextCompaction")};
}

QSet<QString> ActivityNormalizer::registeredProtocolEventTypes() {
    return {QStringLiteral("approval.expired"),
            QStringLiteral("approval.requested"),
            QStringLiteral("approval.resolved"),
            QStringLiteral("assistant.delta"),
            QStringLiteral("command.output_delta"),
            QStringLiteral("item.completed"),
            QStringLiteral("item.started"),
            QStringLiteral("provider.protocol_error"),
            QStringLiteral("provider.request_declined"),
            QStringLiteral("provider.runtime"),
            QStringLiteral("runtime.error"),
            QStringLiteral("session.created"),
            QStringLiteral("session.renamed"),
            QStringLiteral("session.provider_changed"),
            QStringLiteral("session.context_reset"),
            QStringLiteral("session.context_resumed"),
            QStringLiteral("session.configuration_changed"),
            QStringLiteral("conversation.context_changed"),
            QStringLiteral("session.forked"),
            QStringLiteral("turn.completed"),
            QStringLiteral("turn.queued"),
            QStringLiteral("turn.started"),
            QStringLiteral("turn.steered"),
            QStringLiteral("user.message")};
}

ActivityNormalizer::ProtocolEventPolicy
ActivityNormalizer::protocolPolicy(const QString& eventType) {
    if (eventType == QStringLiteral("item.started") ||
        eventType == QStringLiteral("item.completed") ||
        eventType == QStringLiteral("user.message"))
        return ProtocolEventPolicy::NormalizeItem;
    if (eventType == QStringLiteral("assistant.delta") ||
        eventType == QStringLiteral("command.output_delta"))
        return ProtocolEventPolicy::MergeDelta;
    if (eventType.startsWith(QStringLiteral("approval.")))
        return ProtocolEventPolicy::Approval;
    if (eventType == QStringLiteral("runtime.error"))
        return ProtocolEventPolicy::Error;
    if (eventType.startsWith(QStringLiteral("session.")) ||
        eventType.startsWith(QStringLiteral("turn.")))
        return ProtocolEventPolicy::Metadata;
    return ProtocolEventPolicy::Generic;
}

void TranscriptLifecycleMerger::apply(TranscriptEvent event) {
    const QString key = event.identity.stableKey();
    const auto found = indexByKey_.constFind(key);
    if (found == indexByKey_.constEnd()) {
        indexByKey_.insert(key, events_.size());
        events_.append(std::move(event));
        return;
    }

    TranscriptEvent& current = events_[*found];
    if (event.phase == TranscriptPhase::Delta) {
        current.body += event.body;
        QVariantMap details = current.details;
        const QString output = event.details.value(QStringLiteral("output")).toString();
        if (!output.isEmpty())
            details.insert(QStringLiteral("output"),
                           details.value(QStringLiteral("output")).toString() + output);
        current.details = details;
        current.phase = TranscriptPhase::Delta;
        return;
    }

    const TranscriptIdentity identity = current.identity;
    current = std::move(event);
    current.identity = identity;
}

QVariantList TranscriptLifecycleMerger::variantEvents() const {
    QVariantList result;
    result.reserve(events_.size());
    for (const auto& event : events_) {
        if (event.visible)
            result.append(event.toVariantMap());
    }
    return result;
}

} // namespace faifocode
