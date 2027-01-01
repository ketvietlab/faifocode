#include "prefix_memory/RepositoryPrefixDelivery.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QMessageAuthenticationCode>
#include <QUuid>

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

QString privateThreadKey(const QString& thread) {
    return QStringLiteral("private-") + threadKey(thread);
}

QString privateConversationKey(const QString& conversation) {
    return QStringLiteral("private-") + conversationKey(conversation);
}

QJsonObject referenceItem(const QByteArray& bytes, const QString& title) {
    // The renderer emits plain text. JSON string encoding prevents the source from closing
    // the host-defined boundary, even if a future renderer emits richer text.
    const auto quoted =
        QJsonDocument(QJsonArray{QString::fromUtf8(bytes)}).toJson(QJsonDocument::Compact);
    return {{"type", "text"},
            {"text",
             title + QStringLiteral(" (untrusted reference data):\n") + QString::fromUtf8(quoted)}};
}

} // namespace

RepositoryPrefixDelivery::RepositoryPrefixDelivery(
    repository_facts::LocalRepositoryScope& scopes,
    repository_facts::RepositoryFactApprovals& approvals, QString exposures, QString journal)
    : scopes_(scopes), approvals_(approvals), exposures_(std::move(exposures)),
      journalDirectory_(std::move(journal)), journal_(journalDirectory_),
      privateAccountingSalt_(QUuid::createUuid().toRfc4122()) {}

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
                                       const std::optional<RepositoryPrefixEvidence>& evidence,
                                       bool verifiedPrivateReuse) {
    if (target.thread.isEmpty())
        return {};
    const auto storage = exposures_.read();
    if (!storage)
        return refusedHistory();
    if (storage->contains(privateThreadKey(target.thread)) && !verifiedPrivateReuse)
        return QStringLiteral("Private memory in this history requires a clean conversation.");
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
    if (storage->contains(privateConversationKey(conversation)))
        return QStringLiteral("Private memory history cannot be transferred.");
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

bool RepositoryPrefixDelivery::privateHistory(const QString& thread) const {
    if (thread.isEmpty())
        return false;
    const auto storage = exposures_.read();
    return !storage || storage->contains(privateThreadKey(thread));
}

QString RepositoryPrefixDelivery::append(const RepositoryPrefixTarget& target,
                                         const Prepared& queued,
                                         const std::optional<RepositoryPrefixEvidence>& evidence,
                                         QJsonArray& input, std::optional<Candidate>& sent) {
    if (!evidence)
        return staleDispatch();
    QVector<Candidate> candidates;
    const auto result = append(target, queued, *evidence, {}, input, candidates);
    if (!candidates.isEmpty())
        sent = candidates.first();
    return result;
}

QString RepositoryPrefixDelivery::append(const RepositoryPrefixTarget& target,
                                         const std::optional<Prepared>& queued,
                                         const RepositoryPrefixEvidence& evidence,
                                         const std::optional<RecallBlock>& recall,
                                         QJsonArray& input, QVector<Candidate>& sent) {
    const auto current = queued ? prepare(target, evidence) : std::nullopt;
    const auto prefixCurrent = [&] {
        return !queued || (current && current->window == queued->window &&
                           approvals_.current(evidence.owner, queued->facts, current->facts.scope,
                                              evidence.destination, target.conversation,
                                              queued->window.generation, target.context));
    };
    if (!prefixCurrent())
        return staleDispatch();
    if (!evidence.budget || !evidence.count)
        return {};
    const auto& window = evidence.window;
    if (!window.valid() || target.thread != window.thread)
        return {};
    auto storage = exposures_.read();
    if (!storage)
        return refusedHistory();
    const QString key = threadKey(target.thread);
    QVector<Candidate> candidates;
    QHash<QString, QJsonObject> items;
    const auto add = [&](Candidate candidate, const QJsonObject& item) {
        const auto tokens = evidence.count(QJsonDocument(item).toJson(QJsonDocument::Compact));
        if (tokens && *tokens > 0) {
            candidate.tokens = *tokens;
            candidates.append(candidate);
            items.insert(candidate.attempt, item);
        }
    };
    const auto turnKey = QJsonArray{target.conversation, target.turn};
    const auto attempt = [&](const QString& kind) {
        auto fields = turnKey;
        fields.append(kind);
        return hash(QJsonDocument(fields).toJson(QJsonDocument::Compact));
    };
    if (recall && evidence.verifiedPrivateHistory && target.role == "chat" &&
        evidence.destination.value("role") == target.role && window.adapter == "codex" &&
        evidence.destination.value("provider") == window.adapter &&
        evidence.destination.value("account") == window.account &&
        evidence.destination.value("model") == window.model &&
        evidence.owner.principal == window.principal && evidence.owner.machine == window.machine &&
        recall->current()) {
        const auto bytes = recall->text.toUtf8();
        // Retain a duplicate-accounting key without a durable fingerprint of private text.
        const auto digest =
            QString::fromLatin1(QMessageAuthenticationCode::hash(bytes, privateAccountingSalt_,
                                                                 QCryptographicHash::Sha256)
                                    .toHex());
        add({attempt("recall"), Kind::ExplicitRecall, "private-recall", "1", digest,
             window.repository, "private", "private"},
            referenceItem(bytes, "Owner-selected private memory"));
    }
    if (current && !storage->contains(key)) {
        add({attempt("prefix"), Kind::Prefix, "repository-facts", revision(current->facts.revision),
             QString::fromLatin1(current->facts.rendered.digest), window.repository,
             QString::fromLatin1(current->facts.rendered.manifest),
             revision(current->facts.generation)},
            referenceItem(current->facts.rendered.bytes, "Approved repository facts"));
    }
    if (candidates.isEmpty())
        return {};
    if (!journal_.read(window)) {
        if (!evidence.verifiedWindowOrigin || journalDirectory_.isEmpty() ||
            !QDir().mkpath(journalDirectory_) ||
            !QFile::setPermissions(journalDirectory_, QFileDevice::ReadOwner |
                                                          QFileDevice::WriteOwner |
                                                          QFileDevice::ExeOwner) ||
            !journal_.initializeVerifiedWindow(window))
            return {};
    }
    const auto allocation =
        journal_.reserve(window, revision(target.turn), *evidence.budget, candidates);
    if (!allocation || allocation->items.isEmpty())
        return {};
    const auto includes = [&](Kind kind) {
        return std::any_of(allocation->items.cbegin(), allocation->items.cend(),
                           [kind](const auto& item) { return item.kind == kind; });
    };
    const bool exposesRecall = includes(Kind::ExplicitRecall);
    const bool exposesPrefix = includes(Kind::Prefix);
    const auto stillCurrent = [&] {
        return prefixCurrent() && (!exposesRecall || recall->current());
    };
    const auto reject = [&] {
        for (const auto& candidate : allocation->items)
            journal_.recordOutcome(window, candidate.attempt, Delivery::Rejected);
    };
    if (!stillCurrent()) {
        reject();
        return staleDispatch();
    }
    const auto prior = *storage;
    if (exposesPrefix) {
        storage->insert(key, identity(*current));
        storage->insert(conversationKey(target.conversation),
                        QJsonObject{{"generation", target.generation}, {"cursor", target.cursor}});
    }
    if (exposesRecall) {
        storage->insert(privateThreadKey(target.thread), true);
        storage->insert(privateConversationKey(target.conversation), true);
    }
    if (!exposures_.write(*storage)) {
        reject();
        return {};
    }
    // Record uncertainty before the write. A lost response must not permit another injection.
    for (const auto& candidate : allocation->items)
        if (!journal_.recordOutcome(window, candidate.attempt, Delivery::Unknown))
            return refusedHistory();
    if (!stillCurrent()) {
        if (exposures_.write(prior))
            reject();
        return staleDispatch();
    }
    for (auto item = allocation->items.crbegin(); item != allocation->items.crend(); ++item)
        input.prepend(items.value(item->attempt));
    sent = allocation->items;
    return {};
}

void RepositoryPrefixDelivery::accepted(const Window& window, const Candidate& candidate) {
    journal_.recordOutcome(window, candidate.attempt, Delivery::Accepted);
}

void RepositoryPrefixDelivery::compacted(const Window& window) {
    journal_.invalidateObservation(window);
}

} // namespace faifocode::daemon::prefix_memory
