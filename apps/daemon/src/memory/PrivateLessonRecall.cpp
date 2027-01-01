#include "memory/PrivateLessonsState.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <tuple>
#include <utility>

namespace faifocode::daemon::memory {
namespace {

struct Candidate {
    Preview preview;
    int score{0};
    unsigned reasons{0};
};

struct Selectors {
    QStringList terms;
    QStringList paths;
    QStringList symbols;
};

std::optional<Selectors> selectors(const SearchRequest& request) {
    if (request.terms.size() > 16 || request.paths.size() > 8 || request.symbols.size() > 8 ||
        request.existingSummaries.size() > 64 || request.delivered.size() > 64)
        return {};
    for (const auto& input : request.terms)
        if (input.size() > 256)
            return {};
    Selectors selected{normalizedTerms(request.terms), request.paths, request.symbols};
    if (selected.terms.size() > 16)
        return {};
    selected.paths.removeDuplicates();
    selected.symbols.removeDuplicates();
    if (!std::all_of(selected.paths.cbegin(), selected.paths.cend(), validPath) ||
        !std::all_of(selected.symbols.cbegin(), selected.symbols.cend(), qualified))
        return {};
    return selected;
}

QString binding(const Scope& scope, const QList<qint64>& fence) {
    QJsonArray key{scope.account, scope.worktree, scope.contextRevision, scope.permissionRevision};
    for (const auto revision : fence)
        key.append(revision);
    return QString::fromUtf8(QJsonDocument(key).toJson(QJsonDocument::Compact));
}

bool conflicts(const Candidate& left, const Candidate& right) {
    const auto& a = left.preview.draft;
    const auto& b = right.preview.draft;
    if (a.summary == b.summary || a.source.path != b.source.path ||
        a.source.symbol != b.source.symbol)
        return false;
    return a.source.firstLine < b.source.firstLine + b.source.lineCount &&
           b.source.firstLine < a.source.firstLine + a.source.lineCount &&
           (a.terms == b.terms || a.applicability == b.applicability);
}

constexpr auto candidateQuery =
    "SELECT v.id,v.version,v.summary,v.applicability,v.terms,v.path,v.symbol,"
    " v.first_line,v.line_count,v.digest,v.estimate,v.confirmed,v.deadline,v.suspended"
    " FROM selectors s JOIN lessons l ON l.scope=s.scope AND l.id=s.id AND l.current=s.version"
    " JOIN versions v ON v.scope=s.scope AND v.id=s.id AND v.version=s.version"
    " WHERE s.scope=? AND s.kind=? AND s.value=? AND l.destination=? AND l.forgotten=0"
    " AND v.confirmed>0 AND v.deadline>? AND v.suspended=0"
    " AND (?=0 OR v.symbol IN (SELECT value FROM json_each(?))) LIMIT 65";

} // namespace

SearchResult PrivateLessons::search(const Scope& scope, const QString& turn,
                                    const SearchRequest& request) {
    const auto fence = state_->access(scope);
    if (!fence || !validIdentifier(turn))
        return {};
    const auto stamp = state_->now();
    const auto selected = selectors(request);
    if (!stamp || !selected)
        return {};
    const auto project = state_->projectKey(scope);
    const auto destination = state_->destinationKey(scope);
    const auto turnBinding = binding(scope, *fence);
    {
        auto existing =
            state_->query("SELECT 1 FROM turns WHERE scope=? AND conversation=? AND turn=?",
                          {project, scope.conversation, turn});
        if (!existing.isActive() || existing.next())
            return {};
    }

    // Exact path and symbol selectors are mandatory whenever included. Use the
    // index for the most selective kind before applying the candidate bound.
    const int kind = !selected->paths.isEmpty() ? 1 : !selected->symbols.isEmpty() ? 2 : 0;
    const auto& keys = kind == 1   ? selected->paths
                       : kind == 2 ? selected->symbols
                                   : selected->terms;
    const bool filterSymbols = kind == 1 && !selected->symbols.isEmpty();
    const auto symbols =
        QJsonDocument(QJsonArray::fromStringList(selected->symbols)).toJson(QJsonDocument::Compact);
    QHash<QString, Preview> possible;
    for (const auto& key : keys) {
        auto rows = state_->query(candidateQuery, {project, kind, key, destination, *stamp,
                                                   filterSymbols, QString::fromUtf8(symbols)});
        if (!rows.isActive())
            return {};
        while (rows.next()) {
            auto preview = State::preview(rows);
            const auto id = preview.version.id;
            possible.insert(id, std::move(preview));
            if (possible.size() > 64)
                return {SearchStatus::Narrow, {}};
        }
    }
    {
        auto started =
            state_->query("INSERT INTO turns(scope,conversation,turn,binding) VALUES(?,?,?,?)"
                          " ON CONFLICT DO NOTHING RETURNING evidence_used",
                          {project, scope.conversation, turn, turnBinding});
        if (!started.next())
            return {};
    }

    QHash<QString, QSet<QPair<QString, qint64>>> locations;
    for (const auto& saved : std::as_const(possible)) {
        const auto& source = saved.draft.source;
        if (!source.symbol.isEmpty() &&
            (selected->paths.isEmpty() || selected->paths.contains(source.path)))
            locations[source.symbol].insert({source.path, source.firstLine});
    }

    QList<Candidate> candidates;
    for (const auto& saved : std::as_const(possible)) {
        const auto& draft = saved.draft;
        const auto& source = draft.source;
        const bool path = selected->paths.contains(source.path);
        const bool symbol =
            selected->symbols.contains(source.symbol) && locations.value(source.symbol).size() == 1;
        if ((!selected->paths.isEmpty() && !path) || (!selected->symbols.isEmpty() && !symbol))
            continue;
        int terms = 0;
        for (const auto& term : selected->terms)
            if (draft.terms.contains(term))
                ++terms;
        const int score = 4 * int(path) + 3 * int(symbol) + std::min(terms, 2);
        if (score < 2)
            continue;
        unsigned reasons = 0;
        if (path)
            reasons |= unsigned(MatchReason::Path);
        if (symbol)
            reasons |= unsigned(MatchReason::Symbol);
        if (terms)
            reasons |= unsigned(MatchReason::Terms);
        const auto evidence = state_->evidence(scope, source, false);
        if (evidence.state != EvidenceState::Current) {
            if (!state_->current(scope, saved, *fence))
                continue;
            if (evidence.state == EvidenceState::Deleted &&
                state_->markSourceDeleted(scope, source.path))
                resumeCleanup();
            state_->suspend(scope, saved.version);
            if (evidence.state == EvidenceState::Conflict)
                return {SearchStatus::Conflict, {}};
            continue;
        }
        candidates.append({saved, score, reasons});
    }

    candidates.removeIf([&](const Candidate& candidate) {
        return !state_->current(scope, candidate.preview, *fence);
    });
    QSet<qsizetype> disputed;
    for (qsizetype index = 0; index < candidates.size(); ++index) {
        for (qsizetype other = index + 1; other < candidates.size(); ++other) {
            if (conflicts(candidates.at(index), candidates.at(other))) {
                disputed.insert(index);
                disputed.insert(other);
            }
        }
    }
    if (!disputed.isEmpty()) {
        Transaction transaction(state_->db);
        if (!transaction)
            return {};
        for (const auto index : disputed)
            if (!state_->suspend(scope, candidates.at(index).preview.version))
                return {};
        return transaction.commit() ? SearchResult{SearchStatus::Conflict, {}} : SearchResult{};
    }

    const auto order = [](const Candidate& candidate) {
        const auto& source = candidate.preview.draft.source;
        return std::tuple{-candidate.score, source.symbol.isEmpty(), source.lineCount,
                          candidate.preview.version.id};
    };
    std::sort(
        candidates.begin(), candidates.end(),
        [&](const Candidate& left, const Candidate& right) { return order(left) < order(right); });

    QList<Match> matches;
    QSet<QString> summaries;
    for (const auto& candidate : std::as_const(candidates)) {
        const auto& saved = candidate.preview;
        const auto& draft = saved.draft;
        if (summaries.contains(draft.summary) ||
            request.existingSummaries.contains(draft.summary) ||
            request.delivered.contains(saved.version) || !state_->checkEvidence(scope, saved) ||
            !state_->current(scope, saved, *fence))
            continue;
        summaries.insert(draft.summary);
        matches.append({saved.version, draft.summary, draft.source.path, draft.source.symbol,
                        candidate.reasons, candidate.score, draft.estimatedTokens});
        if (matches.size() == 3)
            break;
    }
    matches.removeIf([&](const Match& match) {
        const auto saved = state_->preview(scope, match.version);
        return !saved || !state_->current(scope, *saved, *fence);
    });
    if (matches.isEmpty())
        return {};
    Transaction transaction(state_->db);
    if (!transaction)
        return {};
    for (const auto& match : std::as_const(matches))
        if (!state_->execute("INSERT INTO receipts VALUES(?,?,?,?,?,?)",
                             {project, scope.conversation, turn, match.version.id,
                              match.version.number, match.reasons}))
            return {};
    if (!state_->execute("DELETE FROM receipts WHERE rowid IN"
                         " (SELECT rowid FROM receipts WHERE scope=? AND conversation=?"
                         " ORDER BY rowid DESC LIMIT -1 OFFSET 96)",
                         {project, scope.conversation}) ||
        !transaction.commit())
        return {};
    return {SearchStatus::Matches, matches};
}

QList<Receipt> PrivateLessons::receipts(const Scope& scope, const QString& turn) {
    const auto fence = state_->access(scope);
    if (!fence || !validIdentifier(turn))
        return {};
    QList<Receipt> receipts;
    {
        auto rows = state_->query(
            "SELECT r.id,r.version,r.reasons FROM receipts r JOIN turns t "
            "USING(scope,conversation,turn)"
            " WHERE r.scope=? AND r.conversation=? AND r.turn=? AND t.binding=? ORDER BY r.rowid",
            {state_->projectKey(scope), scope.conversation, turn, binding(scope, *fence)});
        while (rows.next())
            receipts.append({{rows.value(0).toString(), rows.value(1).toLongLong()},
                             rows.value(2).toUInt(),
                             0});
    }

    for (auto& receipt : receipts) {
        const auto saved = state_->preview(scope, receipt.version);
        if (saved && state_->current(scope, *saved, *fence) && state_->checkEvidence(scope, *saved))
            receipt.estimatedTokens = saved->draft.estimatedTokens;
    }
    receipts.removeIf([&](const Receipt& receipt) {
        const auto saved = state_->preview(scope, receipt.version);
        return receipt.estimatedTokens == 0 || !saved || !state_->current(scope, *saved, *fence);
    });
    return receipts;
}

std::optional<QList<SelectedSummary>>
PrivateLessons::selectSummaries(const Scope& scope, const QString& turn,
                                const QList<Version>& selected) {
    const auto fence = state_->access(scope);
    if (!fence || selected.isEmpty() || selected.size() > 3)
        return {};
    const auto offered = receipts(scope, turn);
    QList<SelectedSummary> summaries;
    QList<Version> included;
    for (const auto& version : selected) {
        if (included.contains(version))
            continue;
        const auto receipt = std::find_if(offered.cbegin(), offered.cend(), [&](const auto& item) {
            return item.version == version;
        });
        if (receipt == offered.cend())
            return {};
        const auto saved = state_->preview(scope, version);
        if (!saved || !state_->current(scope, *saved, *fence))
            return {};
        included.append(version);
        summaries.append({*receipt, saved->draft.source, saved->draft.summary});
    }
    return summaries;
}

QString PrivateLessons::read(const Scope& scope, const QString& turn, const Version& version) {
    const auto fence = state_->access(scope);
    if (!fence || !validIdentifier(turn))
        return {};
    const auto saved = state_->preview(scope, version);
    if (!saved || !state_->current(scope, *saved, *fence))
        return {};
    const auto project = state_->projectKey(scope);
    {
        auto used = state_->query(
            "UPDATE turns SET evidence_used=1 WHERE scope=? AND conversation=? AND turn=?"
            " AND binding=? AND evidence_used=0 AND EXISTS(SELECT 1 FROM receipts r"
            " WHERE r.scope=turns.scope AND r.conversation=turns.conversation AND r.turn=turns.turn"
            " AND r.id=? AND r.version=?) RETURNING evidence_used",
            {project, scope.conversation, turn, binding(scope, *fence), version.id,
             version.number});
        if (!used.next())
            return {};
    }
    const auto excerpt = state_->evidence(scope, saved->draft.source, true);
    if (!state_->current(scope, *saved, *fence))
        return {};
    if (excerpt.state != EvidenceState::Current) {
        if (excerpt.state == EvidenceState::Deleted &&
            state_->markSourceDeleted(scope, saved->draft.source.path))
            resumeCleanup();
        state_->suspend(scope, version);
        return {};
    }
    return excerpt.excerpt;
}

} // namespace faifocode::daemon::memory
