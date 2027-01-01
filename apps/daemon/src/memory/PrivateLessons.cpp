#include "memory/PrivateLessonsState.h"

#include <QCryptographicHash>
#include <QUuid>

#include <limits>
#include <utility>

namespace faifocode::daemon::memory {
namespace {
constexpr qint64 reviewSeconds = 30 * 24 * 60 * 60;
constexpr qint64 maximumRevision = std::numeric_limits<qint64>::max() - 1;
constexpr int termSelector = 0;
constexpr int pathSelector = 1;
constexpr int symbolSelector = 2;

bool prepareDraft(Draft& draft) {
    if (draft.terms.size() > 16)
        return false;
    for (const auto& term : draft.terms)
        if (!screened(term, 48))
            return false;
    draft.terms = normalizedTerms(draft.terms);
    const auto& source = draft.source;
    return screened(draft.summary, 640) && screened(draft.applicability, 320) &&
           draft.terms.size() <= 16 && validPath(source.path) &&
           (source.symbol.isEmpty() || qualified(source.symbol)) && source.digest.size() == 32 &&
           source.firstLine > 0 && source.firstLine <= 1'000'000 && source.lineCount > 0 &&
           source.lineCount <= 12 && draft.estimatedTokens > 0 && draft.estimatedTokens <= 800;
}
} // namespace

PrivateLessons::PrivateLessons(std::unique_ptr<State> state) : state_(std::move(state)) {}
PrivateLessons::~PrivateLessons() = default;

std::unique_ptr<PrivateLessons> PrivateLessons::open(const QString& stateDirectory,
                                                     Authority authority) {
    auto state = std::make_unique<State>(std::move(authority));
    if (!state->open(stateDirectory))
        return {};
    auto store = std::unique_ptr<PrivateLessons>(new PrivateLessons(std::move(state)));
    store->resumeCleanup();
    return store;
}

Grant PrivateLessons::grant(const Scope& scope, const GrantLevel level) const {
    return state_->authorized(scope) ? state_->grant(scope, level) : Grant{};
}

Status PrivateLessons::setGrant(const Scope& scope, const GrantLevel level,
                                const qint64 expectedRevision, const bool enabled) {
    const auto key = state_->grantKey(scope, level);
    if (key.isEmpty() || !state_->authorized(scope))
        return Status::Unavailable;
    if (expectedRevision < 0 || expectedRevision >= maximumRevision)
        return Status::Invalid;
    Transaction transaction(state_->db);
    if (!transaction)
        return Status::Unavailable;
    const auto saved = state_->grant(scope, level);
    if (saved.revision == expectedRevision + 1 && saved.enabled == enabled)
        return Status::Applied;
    if (saved.revision != expectedRevision)
        return Status::Stale;
    if (saved.enabled == enabled)
        return Status::Applied;
    if (!state_->execute("INSERT INTO grants VALUES(?,?,?) ON CONFLICT(scope) DO UPDATE"
                         " SET revision=excluded.revision,enabled=excluded.enabled",
                         {key, expectedRevision + 1, enabled}) ||
        !transaction.commit())
        return Status::Unavailable;
    return Status::Applied;
}

std::optional<Preview> PrivateLessons::save(const Scope& scope, const QString& nonce, Draft draft,
                                            const std::optional<Version>& edit) {
    const auto fence = state_->access(scope);
    if (!fence || !validIdentifier(nonce) || !prepareDraft(draft) ||
        (edit && (edit->number <= 0 || edit->number >= maximumRevision)))
        return {};
    const auto project = state_->projectKey(scope);
    const auto destination = state_->destinationKey(scope);
    // Retain only the opaque replay fence after forget. A delayed save retry must not create a
    // new lesson after all copies of the original version have been removed.
    const auto operation = QCryptographicHash::hash(project.toUtf8() + '\0' + destination.toUtf8() +
                                                        '\0' + nonce.toUtf8(),
                                                    QCryptographicHash::Sha256);
    {
        auto retry =
            state_->query("SELECT v.id,v.version,v.edit_from FROM versions v JOIN lessons l"
                          " ON v.scope=l.scope AND v.id=l.id AND v.version=l.current"
                          " WHERE v.scope=? AND v.nonce=? AND l.destination=? AND l.forgotten=0",
                          {project, operation, destination});
        if (retry.next()) {
            const Version saved{retry.value(0).toString(), retry.value(1).toLongLong()};
            const bool sameEdit =
                edit ? edit->id == saved.id && edit->number == retry.value(2).toLongLong()
                     : retry.value(2).toLongLong() == 0;
            const auto result = state_->preview(scope, saved);
            return sameEdit && result && result->draft == draft ? result : std::nullopt;
        }
    }

    if (state_->evidence(scope, draft.source, false).state != EvidenceState::Current ||
        state_->access(scope) != fence)
        return {};
    Transaction transaction(state_->db);
    if (!transaction)
        return {};
    if (!state_->execute("INSERT INTO save_operations VALUES(?)", {operation}))
        return {};
    const Version version = edit ? Version{edit->id, edit->number + 1}
                                 : Version{QUuid::createUuid().toString(QUuid::WithoutBraces), 1};
    if (edit) {
        if (!state_->preview(scope, *edit) || !state_->suspend(scope, *edit) ||
            !state_->execute("UPDATE lessons SET current=? WHERE scope=? AND id=?",
                             {version.number, project, version.id}))
            return {};
    } else if (!state_->execute("INSERT INTO lessons(scope,id,destination,current) VALUES(?,?,?,?)",
                                {project, version.id, destination, version.number})) {
        return {};
    }

    const auto& source = draft.source;
    if (!state_->execute(
            "INSERT INTO versions(scope,id,version,nonce,summary,applicability,terms,"
            " path,symbol,first_line,line_count,digest,estimate,edit_from,origin_worktree)"
            " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
            {project, version.id, version.number, operation, draft.summary, draft.applicability,
             draft.terms.isEmpty() ? QStringLiteral("") : draft.terms.join(u' '), source.path,
             source.symbol.isEmpty() ? QStringLiteral("") : source.symbol, source.firstLine,
             source.lineCount, source.digest, draft.estimatedTokens, edit ? edit->number : 0,
             scope.worktree}))
        return {};
    if (!transaction.commit())
        return {};
    return Preview{version, std::move(draft), 0, 0, false};
}

QList<Preview> PrivateLessons::list(const Scope& scope) const {
    if (!state_->authorized(scope))
        return {};
    auto rows = state_->query(
        "SELECT v.id,v.version,v.summary,v.applicability,v.terms,v.path,v.symbol,"
        " v.first_line,v.line_count,v.digest,v.estimate,v.confirmed,v.deadline,v.suspended"
        " FROM lessons l JOIN versions v ON l.scope=v.scope AND l.id=v.id AND l.current=v.version"
        " WHERE l.scope=? AND l.destination=? AND l.forgotten=0 ORDER BY l.id LIMIT 64",
        {state_->projectKey(scope), state_->destinationKey(scope)});
    QList<Preview> previews;
    while (rows.next())
        previews.append(State::preview(rows));
    return previews;
}

std::optional<Preview> PrivateLessons::preview(const Scope& scope, const Version& version) const {
    return state_->authorized(scope) ? state_->preview(scope, version) : std::nullopt;
}

Status PrivateLessons::approve(const Scope& scope, const Version& version) {
    const auto fence = state_->access(scope);
    if (!fence)
        return Status::Unavailable;
    const auto saved = state_->preview(scope, version);
    if (!saved)
        return Status::Unavailable;
    if (saved->suspended)
        return Status::Stale;
    if (!state_->checkEvidence(scope, *saved) || state_->access(scope) != fence)
        return Status::Unavailable;
    const auto stamp = state_->now();
    const auto current = state_->preview(scope, version);
    if (!stamp || *stamp > maximumRevision - reviewSeconds || !current || current->suspended)
        return Status::Unavailable;
    if (current->confirmedAt)
        return current->reviewDeadline > *stamp ? Status::Applied : Status::Stale;

    const auto project = state_->projectKey(scope);
    Transaction transaction(state_->db);
    if (!transaction ||
        !state_->execute(
            "UPDATE versions SET confirmed=?,deadline=? WHERE scope=? AND id=? AND version=?",
            {*stamp, *stamp + reviewSeconds, project, version.id, version.number}))
        return Status::Unavailable;

    const auto insert = [&](const int kind, const QString& value) {
        return state_->execute("INSERT INTO selectors VALUES(?,?,?,?,?)",
                               {project, kind, value, version.id, version.number});
    };
    for (const auto& term : saved->draft.terms)
        if (!insert(termSelector, term))
            return Status::Unavailable;
    const auto& source = saved->draft.source;
    if (!insert(pathSelector, source.path) ||
        (!source.symbol.isEmpty() && !insert(symbolSelector, source.symbol)) ||
        !transaction.commit())
        return Status::Unavailable;
    return Status::Applied;
}

Status PrivateLessons::revoke(const Scope& scope, const Version& version) {
    if (!state_->authorized(scope) || !state_->preview(scope, version))
        return Status::Unavailable;
    return state_->suspend(scope, version) ? Status::Applied : Status::Unavailable;
}

Status PrivateLessons::forget(const Scope& scope, const QString& id) {
    if (!state_->authorized(scope) || !validIdentifier(id))
        return Status::Unavailable;
    const auto project = state_->projectKey(scope);
    const auto destination = state_->destinationKey(scope);
    {
        auto marked = state_->query(
            "UPDATE lessons SET forgotten=1 WHERE scope=? AND id=? AND destination=? RETURNING id",
            {project, id, destination});
        if (!marked.isActive())
            return Status::Unavailable;
        // A nonexistent or denied ID cannot observe an unrelated pending cleanup.
        if (!marked.next())
            return Status::Applied;
    }
    return resumeCleanup() ? Status::Applied : Status::CleanupPending;
}

Status PrivateLessons::sourceDeleted(const Scope& scope, const QString& path) {
    if (!state_->authorized(scope) || !validPath(path))
        return Status::Unavailable;
    // Every historical version is a dependency, including ones that were edited into a draft
    // using a different source. The update is committed before cleanup is attempted.
    if (!state_->execute("UPDATE lessons SET forgotten=1 WHERE scope=? AND id IN"
                         " (SELECT id FROM versions WHERE scope=? AND path=?)",
                         {state_->projectKey(scope), state_->projectKey(scope), path}))
        return Status::Unavailable;
    return resumeCleanup() ? Status::Applied : Status::CleanupPending;
}

std::optional<Cleanup> PrivateLessons::cleanupStatus(const Scope& scope) const {
    if (!state_->authorized(scope))
        return {};
    const auto project = state_->projectKey(scope);
    auto row = state_->query("SELECT (SELECT count(*) FROM lessons WHERE scope=? AND forgotten=1),"
                             " COALESCE((SELECT completed FROM cleanup_totals WHERE scope=?),0)",
                             {project, project});
    return row.next() ? std::optional{Cleanup{row.value(0).toLongLong(), row.value(1).toLongLong()}}
                      : std::nullopt;
}

void PrivateLessons::conversationDeleted(const QString& conversation) {
    {
        Transaction transaction(state_->db);
        if (!transaction ||
            !state_->execute(
                "UPDATE lessons SET forgotten=1 WHERE json_extract(destination,'$[0]')=?",
                {conversation}) ||
            !state_->execute("DELETE FROM turns WHERE conversation=?", {conversation}) ||
            !transaction.commit())
            return;
    }
    resumeCleanup();
}

void PrivateLessons::removeDeletedConversations(const QSet<QString>& live) {
    QSet<QString> removed;
    {
        auto rows = state_->query("SELECT DISTINCT json_extract(destination,'$[0]') FROM lessons"
                                  " UNION SELECT DISTINCT conversation FROM turns");
        while (rows.next()) {
            const auto conversation = rows.value(0).toString();
            if (!live.contains(conversation))
                removed.insert(conversation);
        }
    }
    for (const auto& conversation : std::as_const(removed))
        conversationDeleted(conversation);
}

bool PrivateLessons::resumeCleanup() {
    Transaction transaction(state_->db);
    // Content-free totals survive cleanup. The foreign keys clear versions, selectors and
    // restricted receipts in the same transaction as removal of the revocation markers.
    return transaction &&
           state_->execute("INSERT INTO cleanup_totals SELECT scope,count(*) FROM lessons"
                           " WHERE forgotten=1 GROUP BY scope ON CONFLICT(scope) DO UPDATE"
                           " SET completed=completed+excluded.completed") &&
           state_->execute("DELETE FROM lessons WHERE forgotten=1") && transaction.commit();
}

} // namespace faifocode::daemon::memory
