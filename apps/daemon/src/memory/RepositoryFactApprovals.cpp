#include "memory/RepositoryFactApprovals.h"

#include "memory/RepositoryFactsGit.h"

#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QSet>
#include <QUuid>

#include <limits>

namespace faifocode::daemon::repository_facts {
namespace {

QJsonObject failure(const char* code) { return {{"ok", false}, {"code", QLatin1String(code)}}; }

QJsonObject state(const QJsonObject& stored) {
    return {{"ok", true},
            {"generation", stored.value("generation").toInteger()},
            {"revision", stored.value("revision").toInteger()},
            {"enabled", stored.value("enabled").toBool()},
            {"roles", stored.value("roles").toArray()}};
}

struct Match {
    QJsonObject approval;
    Rendered rendered;
};

std::optional<Match> matching(const Checkout& checkout, const QJsonArray& approvals) {
    QHash<QByteArray, std::optional<Rendered>> renderedBySelection;
    const QDeadlineTimer deadline(1000);
    // Older versions coexist when their source bytes match this specific checkout.
    for (qsizetype index = approvals.size(); index > 0 && !deadline.hasExpired(); --index) {
        const auto approval = approvals.at(index - 1).toObject();
        if (approval.value("renderer").toInt() != rendererVersion)
            continue;
        const auto inputs = parseInputs(approval);
        if (!inputs)
            continue;
        const auto key =
            QJsonDocument(encodeSelection(inputs->sources)).toJson(QJsonDocument::Compact);
        if (!renderedBySelection.contains(key))
            renderedBySelection.insert(key, renderCheckout(checkout, inputs->sources));
        const auto& rendered = renderedBySelection[key];
        if (rendered && rendered->indexMatches &&
            rendered->manifest == approval.value("manifest").toString().toLatin1() &&
            rendered->digest == approval.value("digest").toString().toLatin1())
            return Match{approval, *rendered};
    }
    return {};
}

QJsonObject sourceChanges(const QJsonObject& previous, const Rendered& current) {
    return {{"facts", difference(previous.value("facts").toArray(), current.facts)},
            {"sources", difference(previous.value("sources").toArray(), current.sources)}};
}

} // namespace

RepositoryFactApprovals::RepositoryFactApprovals(QString path, LocalRepositoryScope& scopes)
    : storage_(std::move(path)), scopes_(scopes) {}

QJsonObject RepositoryFactApprovals::control(const LocalOwner& owner, const RepositoryScope& scope,
                                             const QString& action, const QJsonObject& payload,
                                             const QString& conversation) {
    if (!scopes_.current(owner, scope))
        return failure("stale_scope");
    auto all = storage_.read();
    if (!all)
        return failure("unavailable");
    auto stored = all->value(scope.repository).toObject();
    const auto generation = stored.value("generation").toInteger();
    const auto approvals = stored.value("approvals").toArray();
    const auto latest = approvals.isEmpty() ? QJsonObject{} : approvals.last().toObject();
    if (action == "status")
        return state(stored);

    if (action == "preview" || action == "refresh") {
        QJsonObject reference = latest;
        if (action == "refresh") {
            const auto revision = payload.value("revision");
            if (!revision.isUndefined()) {
                reference = {};
                for (const auto& item : approvals)
                    if (item.toObject().value("revision") == revision)
                        reference = item.toObject();
            } else if (const auto match = matching(scope.checkout, approvals)) {
                reference = match->approval;
            }
        }
        const auto inputs = parseInputs(action == "refresh" ? reference : payload);
        if (!inputs)
            return failure("invalid_selection");
        SourceError error = SourceError::Unavailable;
        const auto rendered = renderCheckout(scope.checkout, inputs->sources, &error);
        if (!scopes_.current(owner, scope))
            return failure("source_unavailable");
        if (!rendered) {
            if (error == SourceError::TooLarge)
                return failure("source_too_large");
            if (error == SourceError::InvalidUtf8)
                return failure("source_invalid_utf8");
            return failure("source_unavailable");
        }
        const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        drafts_.insert(scope.repository, {id, scope.checkout, generation, scope.permissionRevision,
                                          *inputs, *rendered});
        return {{"ok", true},
                {"preview", id},
                {"generation", generation},
                {"proposed_revision", stored.value("revision").toInteger() + 1},
                {"repository", scope.repository},
                {"renderer", rendererVersion},
                {"destinations", inputs->destinations},
                {"selection", encodeSelection(inputs->sources)},
                {"facts", rendered->facts},
                {"sources", rendered->sources},
                {"bytes", QString::fromUtf8(rendered->bytes)},
                {"digest", QString::fromLatin1(rendered->digest)},
                {"manifest", QString::fromLatin1(rendered->manifest)},
                {"token_estimate_upper_bound", rendered->bytes.size()},
                {"index_matches", rendered->indexMatches},
                {"changes", sourceChanges(reference, *rendered)}};
    }

    QJsonObject checked{{"generation", payload.value("generation").toInteger(-1)}};
    if (action == "approve")
        checked.insert("preview", payload.value("preview").toString());
    if (action == "enable")
        checked.insert("roles", payload.value("roles").toArray());
    if (action == "pause" || action == "resume")
        checked.insert("conversation", conversation);
    const auto suppliedGeneration = checked.value("generation").toInteger(-1);
    if (suppliedGeneration != generation) {
        // A retry of the last successful mutation returns the same state, with
        // the caller's opaque operation ID bound to the exact request.
        if (stored.value("last_action").toString() == action &&
            stored.value("last_request").toObject() == checked)
            return state(stored);
        return failure("stale_revision");
    }
    if (generation == std::numeric_limits<qint64>::max())
        return failure("unavailable");

    if (action == "approve") {
        const auto it = drafts_.constFind(scope.repository);
        if (it == drafts_.cend() || it->id != payload.value("preview").toString() ||
            it->generation != generation || it->checkout != scope.checkout ||
            it->permissionRevision != scope.permissionRevision)
            return failure("stale_preview");
        const auto rendered = renderCheckout(scope.checkout, it->inputs.sources);
        if (!rendered || rendered->manifest != it->rendered.manifest ||
            rendered->digest != it->rendered.digest ||
            rendered->sourceBinding != it->rendered.sourceBinding)
            return failure("stale_preview");
        auto next = approvals;
        const auto revision = stored.value("revision").toInteger();
        if (next.size() >= 64 || revision == std::numeric_limits<qint64>::max())
            return failure("unavailable");
        next.append(QJsonObject{{"revision", revision + 1},
                                {"renderer", rendererVersion},
                                {"selection", encodeSelection(it->inputs.sources)},
                                {"destinations", it->inputs.destinations},
                                {"manifest", QString::fromLatin1(rendered->manifest)},
                                {"digest", QString::fromLatin1(rendered->digest)},
                                {"sources", rendered->sources},
                                {"facts", rendered->facts}});
        stored.insert("revision", revision + 1);
        stored.insert("approvals", next);
    } else if (action == "enable") {
        const auto match = matching(scope.checkout, approvals);
        const auto roles = payload.value("roles").toArray();
        if (!match || roles.isEmpty() || roles.size() > 4)
            return failure("no_matching_approval");
        QSet<QString> approvedRoles;
        const auto destinations = match->approval.value("destinations").toArray();
        for (const auto& destination : destinations)
            approvedRoles.insert(destination.toObject().value("role").toString());
        for (const auto& role : roles)
            if (!approvedRoles.remove(role.toString()))
                return failure("invalid_role");
        stored.insert("enabled", true);
        stored.insert("roles", roles);
    } else if (action == "disable" || action == "remove") {
        stored.insert("enabled", false);
        stored.remove("roles");
        if (action == "remove") {
            stored.remove("approvals");
            stored.remove("paused");
        }
    } else if (action == "pause" || action == "resume") {
        if (conversation.isEmpty())
            return failure("stale_scope");
        auto paused = stored.value("paused").toObject();
        if (action == "pause")
            paused.insert(conversation, true);
        else
            paused.remove(conversation);
        stored.insert("paused", paused);
    } else {
        return failure("unknown_operation");
    }

    if (!scopes_.current(owner, scope))
        return failure("stale_scope");
    stored.insert("generation", generation + 1);
    stored.insert("last_action", action);
    stored.insert("last_request", checked);
    all->insert(scope.repository, stored);
    if (!storage_.write(*all))
        return failure("unavailable");
    drafts_.remove(scope.repository);
    return state(stored);
}

std::optional<PreparedFacts>
RepositoryFactApprovals::prepare(const LocalOwner& owner, const RepositoryScope& scope,
                                 const QJsonObject& destination, const QString& conversation,
                                 const QString& nativeWindow, const qint64 contextRevision) {
    if (contextRevision < 1 || conversation.isEmpty() || nativeWindow.isEmpty() ||
        !validDestination(destination) || !scopes_.current(owner, scope))
        return {};
    const auto all = storage_.read();
    if (!all)
        return {};
    const auto stored = all->value(scope.repository).toObject();
    if (!stored.value("enabled").toBool() ||
        stored.value("paused").toObject().value(conversation).toBool() ||
        !stored.value("roles").toArray().contains(destination.value("role")))
        return {};
    const auto match = matching(scope.checkout, stored.value("approvals").toArray());
    if (!match || !match->approval.value("destinations").toArray().contains(destination) ||
        !scopes_.current(owner, scope))
        return {};
    return PreparedFacts{scope,
                         destination,
                         conversation,
                         nativeWindow,
                         contextRevision,
                         stored.value("generation").toInteger(),
                         match->approval.value("revision").toInteger(),
                         match->rendered};
}

bool RepositoryFactApprovals::current(const LocalOwner& owner, const PreparedFacts& prepared,
                                      const RepositoryScope& currentScope,
                                      const QJsonObject& destination, const QString& conversation,
                                      const QString& nativeWindow, const qint64 contextRevision) {
    if (currentScope.repository != prepared.scope.repository ||
        currentScope.owner != prepared.scope.owner ||
        currentScope.machine != prepared.scope.machine ||
        currentScope.permissionRevision != prepared.scope.permissionRevision ||
        currentScope.checkout != prepared.scope.checkout || destination != prepared.destination ||
        conversation != prepared.conversation || nativeWindow != prepared.nativeWindow ||
        contextRevision != prepared.contextRevision)
        return false;
    const auto live =
        prepare(owner, currentScope, destination, conversation, nativeWindow, contextRevision);
    return live && live->generation == prepared.generation && live->revision == prepared.revision &&
           live->rendered.manifest == prepared.rendered.manifest &&
           live->rendered.digest == prepared.rendered.digest &&
           live->rendered.sourceBinding == prepared.rendered.sourceBinding;
}

} // namespace faifocode::daemon::repository_facts
