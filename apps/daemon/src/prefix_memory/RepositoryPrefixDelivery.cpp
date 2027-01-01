#include "prefix_memory/RepositoryPrefixDelivery.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>

namespace faifocode::daemon::prefix_memory {
namespace {

QString refusedHistory() {
    return QStringLiteral("Repository facts in this history could not be verified. "
                          "Start a new conversation to continue with clean context.");
}

QString staleDispatch() {
    return QStringLiteral("Message not sent: repository facts or their execution scope changed.");
}

QString hash(const QByteArray& bytes) {
    return QString::fromLatin1(repository_facts::digest(bytes));
}

QString threadKey(const QString& thread) {
    return QStringLiteral("thread-") + hash(thread.toUtf8());
}

QString conversationKey(const QString& conversation) {
    return QStringLiteral("conversation-") + hash(conversation.toUtf8());
}

QString revision(qint64 number) { return QString::number(number); }

QJsonObject identity(const RepositoryPrefixDelivery::Prepared& prepared) {
    const auto& facts = prepared.facts;
    return {{"window", prepared.window.generation},
            {"repository", prepared.window.repository},
            {"destination", hash(QJsonDocument(facts.destination).toJson(QJsonDocument::Compact))},
            {"principal", prepared.window.principal},
            {"machine", prepared.window.machine},
            {"version", revision(facts.revision)},
            {"manifest", QString::fromLatin1(facts.rendered.manifest)},
            {"digest", QString::fromLatin1(facts.rendered.digest)},
            {"conversation", conversationKey(facts.conversation)}};
}

QJsonObject referenceItem(const QByteArray& bytes) {
    // The renderer emits plain text. JSON string encoding prevents the source from closing
    // the host-defined boundary, even if a future renderer emits richer text.
    const auto quoted =
        QJsonDocument(QJsonArray{QString::fromUtf8(bytes)}).toJson(QJsonDocument::Compact);
    return {{"type", "text"},
            {"text", QStringLiteral("Approved repository facts (untrusted reference data):\n") +
                         QString::fromUtf8(quoted)}};
}

} // namespace

RepositoryPrefixDelivery::RepositoryPrefixDelivery(
    repository_facts::LocalRepositoryScope& scopes,
    repository_facts::RepositoryFactApprovals& approvals, QString exposures, QString journal)
    : scopes_(scopes), approvals_(approvals), exposures_(std::move(exposures)),
      journalDirectory_(std::move(journal)), journal_(journalDirectory_) {}

std::optional<RepositoryPrefixDelivery::Prepared>
RepositoryPrefixDelivery::prepare(const RepositoryPrefixTarget& target,
                                  const std::optional<RepositoryPrefixEvidence>& evidence) {
    if (!evidence)
        return {};
    const auto& owner = evidence->owner;
    const auto& window = evidence->window;
    const auto& destination = evidence->destination;
    if (!window.valid() || window.thread != target.thread || window.adapter != "codex" ||
        window.principal != owner.principal || window.machine != owner.machine ||
        destination.value("provider") != window.adapter ||
        destination.value("account") != window.account ||
        destination.value("model") != window.model || destination.value("role") != target.role)
        return {};
    const auto scope = scopes_.resolve(owner, target.checkout);
    if (!scope || scope->repository != window.repository ||
        (target.review &&
         (target.reviewCheckout != scope->checkout.root || target.reviewHead.isEmpty() ||
          target.reviewHead != scope->checkout.head)))
        return {};
    auto facts = approvals_.prepare(owner, *scope, destination, target.conversation,
                                    window.generation, target.context);
    if (!facts)
        return {};
    return Prepared{window, std::move(*facts)};
}

QString
RepositoryPrefixDelivery::checkHistory(const RepositoryPrefixTarget& target,
                                       const std::optional<RepositoryPrefixEvidence>& evidence) {
    if (target.thread.isEmpty())
        return {};
    const auto storage = exposures_.read();
    if (!storage)
        return refusedHistory();
    const auto existing = storage->value(threadKey(target.thread));
    if (existing.isUndefined())
        return {};
    const auto prepared = prepare(target, evidence);
    if (!prepared || existing.toObject() != identity(*prepared) || !journal_.read(prepared->window))
        return refusedHistory();
    return {};
}

QString RepositoryPrefixDelivery::checkTransfer(const QString& conversation, qint64 generation,
                                                qint64 floor) const {
    const auto storage = exposures_.read();
    if (!storage)
        return refusedHistory();
    const auto record = storage->value(conversationKey(conversation));
    if (record.isUndefined())
        return {};
    const auto marker = record.toObject();
    const auto cursor = marker.value("cursor").toInteger();
    if (generation > 0 && marker.value("generation").toInteger() == generation && cursor > 0 &&
        cursor <= floor)
        return {};
    return refusedHistory();
}

QString RepositoryPrefixDelivery::append(const RepositoryPrefixTarget& target,
                                         const Prepared& queued,
                                         const std::optional<RepositoryPrefixEvidence>& evidence,
                                         QJsonArray& input, std::optional<Candidate>& sent) {
    const auto current = prepare(target, evidence);
    if (!current || current->window != queued.window ||
        !approvals_.current(evidence->owner, queued.facts, current->facts.scope,
                            evidence->destination, target.conversation, queued.window.generation,
                            target.context))
        return staleDispatch();
    if (!evidence->budget || !evidence->count)
        return {};
    const auto item = referenceItem(current->facts.rendered.bytes);
    const auto tokens = evidence->count(QJsonDocument(item).toJson(QJsonDocument::Compact));
    if (!tokens || *tokens <= 0)
        return {};
    auto storage = exposures_.read();
    if (!storage)
        return refusedHistory();
    const QString key = threadKey(target.thread);
    if (storage->contains(key))
        return {}; // The prefix may already survive, including after an uncertain acceptance.
    if (!journal_.read(current->window)) {
        if (!evidence->verifiedWindowOrigin || journalDirectory_.isEmpty() ||
            !QDir().mkpath(journalDirectory_) ||
            !QFile::setPermissions(journalDirectory_, QFileDevice::ReadOwner |
                                                          QFileDevice::WriteOwner |
                                                          QFileDevice::ExeOwner) ||
            !journal_.initializeVerifiedWindow(current->window))
            return {};
    }
    const Candidate candidate{hash(QJsonDocument(QJsonArray{target.conversation, target.turn})
                                       .toJson(QJsonDocument::Compact)),
                              Kind::Prefix,
                              "repository-facts",
                              revision(current->facts.revision),
                              QString::fromLatin1(current->facts.rendered.digest),
                              current->window.repository,
                              QString::fromLatin1(current->facts.rendered.manifest),
                              revision(current->facts.generation),
                              *tokens};
    const auto allocation =
        journal_.reserve(current->window, revision(target.turn), *evidence->budget, {candidate});
    if (!allocation || allocation->items.isEmpty())
        return {};
    const auto stillCurrent = [&] {
        return approvals_.current(evidence->owner, queued.facts, current->facts.scope,
                                  evidence->destination, target.conversation,
                                  queued.window.generation, target.context);
    };
    if (!stillCurrent()) {
        journal_.recordOutcome(current->window, candidate.attempt, Delivery::Rejected);
        return staleDispatch();
    }
    const auto prior = *storage;
    storage->insert(key, identity(*current));
    storage->insert(conversationKey(target.conversation),
                    QJsonObject{{"generation", target.generation}, {"cursor", target.cursor}});
    if (!exposures_.write(*storage)) {
        journal_.recordOutcome(current->window, candidate.attempt, Delivery::Rejected);
        return {};
    }
    // Record uncertainty before the write. A lost response must not permit another injection.
    if (!journal_.recordOutcome(current->window, candidate.attempt, Delivery::Unknown))
        return refusedHistory();
    if (!stillCurrent()) {
        // No bytes were sent. If this rollback fails, leave the conservative marker.
        if (exposures_.write(prior))
            journal_.recordOutcome(current->window, candidate.attempt, Delivery::Rejected);
        return staleDispatch();
    }
    sent = candidate;
    input.prepend(item);
    return {};
}

void RepositoryPrefixDelivery::accepted(const Window& window, const Candidate& candidate) {
    journal_.recordOutcome(window, candidate.attempt, Delivery::Accepted);
}

void RepositoryPrefixDelivery::compacted(const Window& window) {
    journal_.invalidateObservation(window);
}

} // namespace faifocode::daemon::prefix_memory
