#include "runtime/SessionHost.h"

#include "memory/PrivateLessonsState.h"
#include "memory/RepositoryFactsGit.h"
#include "providers/CodexAdapter.h"
#include "teams/TeamCoordinator.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QScopedValueRollback>
#include <QStringDecoder>
#include <QTimer>

#include <utility>

namespace faifocode::daemon {
namespace {
using namespace memory;

QJsonObject unavailable() { return {{"ok", false}, {"error_code", "private_memory_unavailable"}}; }
QString hash(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}
QJsonObject versionJson(const Version& version) {
    return {{"id", version.id}, {"version", version.number}};
}
QJsonObject previewJson(const Preview& preview) {
    auto result = versionJson(preview.version);
    const auto& draft = preview.draft;
    result.insert("summary", draft.summary);
    result.insert("applicability", draft.applicability);
    result.insert("terms", QJsonArray::fromStringList(draft.terms));
    result.insert("source",
                  QJsonObject{{"path", draft.source.path},
                              {"symbol", draft.source.symbol},
                              {"first_line", draft.source.firstLine},
                              {"line_count", draft.source.lineCount},
                              {"digest", QString::fromLatin1(draft.source.digest.toHex())}});
    result.insert("estimated_tokens", draft.estimatedTokens);
    result.insert("confirmed_at", preview.confirmedAt);
    result.insert("review_deadline", preview.reviewDeadline);
    result.insert("suspended", preview.suspended);
    result.insert("retention_warning",
                  "Review expires after 30 days. Copies outside the app may survive deletion.");
    return result;
}
QJsonObject statusJson(const Status status) {
    if (status == Status::Unavailable)
        return unavailable();
    return {{"ok", status == Status::Applied || status == Status::CleanupPending},
            {"status", status == Status::Applied          ? "applied"
                       : status == Status::CleanupPending ? "cleanup_pending"
                       : status == Status::Stale          ? "stale"
                                                          : "invalid"}};
}

QList<qint64> grantFence(PrivateLessons& store, const Scope& scope) {
    QList<qint64> revisions;
    for (const auto level :
         {GrantLevel::Owner, GrantLevel::Machine, GrantLevel::Project, GrantLevel::Conversation})
        revisions.append(store.grant(scope, level).revision);
    return revisions;
}

Evidence readSource(const repository_facts::Checkout& checkout, const Source& source,
                    bool excerpt) {
    if (!validPath(source.path))
        return {};
    const auto bytes = repository_facts::readTrackedWorkingFile(checkout, source.path);
    if (!bytes) {
        const QFileInfo file(checkout.root + '/' + source.path);
        if (!file.exists() && !file.isSymLink() &&
            QFileInfo(file.absolutePath()).canonicalFilePath() == file.absolutePath() &&
            repository_facts::inspectCheckout(checkout.root) == checkout)
            return {EvidenceState::Deleted, {}, {}};
        return {};
    }
    if (bytes->contains('\0'))
        return {};
    QStringDecoder decode(QStringDecoder::Utf8);
    const QString text = decode(*bytes);
    if (decode.hasError())
        return {};
    const auto lines = text.split(u'\n');
    if (source.firstLine <= 0 || source.lineCount <= 0 || source.lineCount > 12 ||
        source.firstLine > lines.size() || source.lineCount > lines.size() - source.firstLine + 1)
        return {};
    QString selected;
    for (const auto& line : lines.sliced(source.firstLine - 1, source.lineCount)) {
        if (!selected.isEmpty())
            selected += u'\n';
        selected += line.endsWith(u'\r') ? line.chopped(1) : line;
    }
    if (!screened(selected, 2048, true))
        return {};
    return {EvidenceState::Current, QCryptographicHash::hash(*bytes, QCryptographicHash::Sha256),
            excerpt ? selected : QString{}};
}

struct Reply {
    QJsonObject json;
    QList<Version> references;
    bool recall{false};
};

Reply operate(PrivateLessons& store, const Scope& scope, const repository_facts::Checkout& checkout,
              const QString& turn, const QString& action, const QJsonObject& payload) {
    const Version version{payload.value("id").toString(), payload.value("version").toInteger()};
    if (action == "grant" || action == "set_grant") {
        const auto name = payload.value("level").toString();
        const QHash<QString, GrantLevel> levels{{"owner", GrantLevel::Owner},
                                                {"machine", GrantLevel::Machine},
                                                {"project", GrantLevel::Project},
                                                {"conversation", GrantLevel::Conversation}};
        const auto level = levels.constFind(name);
        if (level == levels.end())
            return {unavailable(), {}};
        if (action == "set_grant" && !payload.value("enabled").isBool())
            return {unavailable(), {}};
        if (action == "set_grant")
            return {statusJson(store.setGrant(scope, *level,
                                              payload.value("expected_revision").toInteger(-1),
                                              payload.value("enabled").toBool())),
                    {}};
        const auto grant = store.grant(scope, *level);
        return {{{"ok", true}, {"revision", grant.revision}, {"enabled", grant.enabled}}, {}};
    }
    if (action == "save" || action == "edit") {
        const auto data = payload.value("draft").toObject();
        const auto locator = data.value("source").toObject();
        Source source{locator.value("path").toString(),
                      locator.value("symbol").toString(),
                      locator.value("first_line").toInteger(),
                      locator.value("line_count").toInteger(),
                      {}};
        const auto evidence = readSource(checkout, source, false);
        if (evidence.state != EvidenceState::Current)
            return {unavailable(), {}};
        source.digest = evidence.digest;
        const auto summary = data.value("summary").toString();
        Draft draft{summary, data.value("applicability").toString(),
                    data.value("terms").toVariant().toStringList(), source,
                    int(summary.toUtf8().size())};
        const auto saved = store.save(scope, payload.value("nonce").toString(), std::move(draft),
                                      action == "edit" ? std::optional{version} : std::nullopt);
        return saved ? Reply{{{"ok", true}, {"lesson", previewJson(*saved)}}, {saved->version}}
                     : Reply{unavailable(), {}};
    }
    if (action == "approve")
        return {statusJson(store.approve(scope, version)), {}};
    if (action == "revoke")
        return {statusJson(store.revoke(scope, version)), {}};
    if (action == "forget")
        return {statusJson(store.forget(scope, version.id)), {}};
    if (action == "cleanup_status") {
        const auto cleanup = store.cleanupStatus(scope);
        return {cleanup ? QJsonObject{{"ok", true},
                                      {"pending", cleanup->pending},
                                      {"completed", cleanup->completed}}
                        : unavailable(),
                {}};
    }
    if (action == "preview") {
        const auto preview = store.preview(scope, version);
        return {{{"ok", true}, {"lesson", preview ? previewJson(*preview) : QJsonObject{}}},
                preview ? QList{version} : QList<Version>{}};
    }
    if (action == "list") {
        QJsonArray lessons;
        QList<Version> references;
        for (const auto& review : store.list(scope)) {
            lessons.append(previewJson(review));
            references.append(review.version);
        }
        return {{{"ok", true}, {"lessons", lessons}}, references};
    }
    if (action == "search") {
        SearchRequest request;
        request.terms = payload.value("terms").toVariant().toStringList();
        request.paths = payload.value("paths").toVariant().toStringList();
        request.symbols = payload.value("symbols").toVariant().toStringList();
        for (const auto& summary : payload.value("existing_summaries").toArray())
            request.existingSummaries.insert(summary.toString());
        const auto result = store.search(scope, turn, request);
        QJsonArray matches;
        QList<Version> references;
        for (const auto& match : result.matches) {
            auto item = versionJson(match.version);
            item.insert("summary", match.summary);
            item.insert("path", match.path);
            item.insert("symbol", match.symbol);
            item.insert("score", match.score);
            item.insert("reasons", int(match.reasons));
            matches.append(item);
            references.append(match.version);
        }
        return {{{"ok", true},
                 {"matches", matches},
                 {"narrow", result.status == SearchStatus::Narrow},
                 {"conflict", result.status == SearchStatus::Conflict}},
                references,
                true};
    }
    if (action == "read") {
        const auto excerpt = store.read(scope, turn, version);
        return {{{"ok", true}, {"excerpt", excerpt}},
                excerpt.isEmpty() ? QList<Version>{} : QList{version},
                true};
    }
    if (action == "receipts") {
        QJsonArray receipts;
        QList<Version> references;
        for (const auto& receipt : store.receipts(scope, turn)) {
            auto item = versionJson(receipt.version);
            item.insert("reasons", int(receipt.reasons));
            item.insert("estimated_tokens", receipt.estimatedTokens);
            receipts.append(item);
            references.append(receipt.version);
        }
        return {{{"ok", true}, {"receipts", receipts}}, references, true};
    }
    return {unavailable(), {}};
}

} // namespace

void SessionHost::initializePrivateMemory() {
    if (journal_->databasePath() == ":memory:")
        return;
    const QString state =
        QFileInfo(QFileInfo(journal_->databasePath()).absolutePath()).canonicalFilePath();
    privateLessons_ = memory::PrivateLessons::open(
        state, {[this](const memory::Scope& scope) {
                    return privateMemoryCurrent_ && privateMemoryCurrent_(scope);
                },
                [] { return std::optional{QDateTime::currentSecsSinceEpoch()}; },
                [this](const memory::Scope&, const memory::Source& source, bool excerpt) {
                    return privateMemoryEvidence_ ? privateMemoryEvidence_(source, excerpt)
                                                  : memory::Evidence{};
                }});
    if (privateLessons_) {
        const auto sessions = journal_->readSessions();
        if (sessions) {
            QSet<QString> live;
            for (const auto& session : *sessions)
                live.insert(session.id);
            privateLessons_->removeDeletedConversations(live);
        }
    }
}

std::optional<StoredSession> SessionHost::privateMemorySession(const QString& id) const {
    const auto pinned = localRepositorySession(id);
    const auto session = sessions_.constFind(id);
    if (!pinned || (teams_ && teams_->teamOf(id)) || session->stored.adapter != "codex")
        return {};
    return session->stored;
}

void SessionHost::probePrivateMemoryAccount(std::function<void(QString)> done) {
    if (!adapter_) {
        done({});
        return;
    }
    const auto callback = std::make_shared<std::function<void(QString)>>(std::move(done));
    const auto finish = [callback](QString account) {
        if (*callback)
            std::exchange(*callback, {})(std::move(account));
    };
    QTimer::singleShot(2'500, this, [finish] { finish({}); });
    adapter_->call("account/read", {{"refreshToken", false}},
                   [finish](const QJsonObject& result, const QString& error) {
                       const auto account = result.value("account").toObject();
                       const auto email =
                           account.value("email").toString().trimmed().toCaseFolded();
                       finish(!error.isEmpty() || email.isEmpty() || email.size() > 320 ||
                                      account.value("type").toString() != "chatgpt"
                                  ? QString{}
                                  : hash("codex-chatgpt:" + email.toUtf8()));
                   });
}

void SessionHost::privateMemoryCommand(const repository_facts::LocalOwner& owner,
                                       const QString& action, const QJsonObject& payload,
                                       CommandCallback done) {
    const auto sessionId = payload.value("session_id").toString();
    const auto initial = privateMemorySession(sessionId);
    if (!privateLessons_ || !owner.current() || !initial ||
        initial->contextRevision != payload.value("context_revision").toInteger(-1)) {
        done(unavailable());
        return;
    }
    const auto repository = localRepositoryScope_.resolve(owner, initial->worktreePath);
    if (!repository) {
        done(unavailable());
        return;
    }

    const auto epoch = memoryAccountEpoch_;
    const auto current = [this, owner, initial, sessionId, epoch] {
        if (memoryAccountEpoch_ != epoch || !owner.current())
            return false;
        const auto session = privateMemorySession(sessionId);
        return session && session->contextRevision == initial->contextRevision &&
               session->worktreePath == initial->worktreePath &&
               session->generation == initial->generation &&
               session->configurationRevision == initial->configurationRevision &&
               session->currentTurnSequence == initial->currentTurnSequence;
    };
    const auto self = QPointer<SessionHost>(this);
    probePrivateMemoryAccount([this, self, current, repository, owner, initial, sessionId, action,
                               payload, done = std::move(done)](const QString& account) mutable {
        if (!self)
            return;
        if (account.isEmpty() || !current() || !localRepositoryScope_.current(owner, *repository)) {
            done(unavailable());
            return;
        }
        const memory::Scope scope{
            repository->owner,
            repository->machine,
            repository->repository,
            hash(repository->checkout.rootIdentity + '\0' + repository->checkout.gitIdentity),
            initial->contextRevision,
            repository->permissionRevision,
            sessionId,
            account};
        const QString turn = QString::number(initial->generation) + '-' +
                             QString::number(initial->currentTurnSequence) + "-next";
        const std::function<bool(const memory::Scope&)> admission =
            [current, scope](const memory::Scope& tested) { return tested == scope && current(); };
        const std::function<memory::Evidence(const memory::Source&, bool)> evidence =
            [checkout = repository->checkout](const memory::Source& source, const bool excerpt) {
                return readSource(checkout, source, excerpt);
            };
        Reply reply;
        QList<qint64> fence;
        {
            QScopedValueRollback currentGuard(privateMemoryCurrent_, admission);
            QScopedValueRollback evidenceGuard(privateMemoryEvidence_, evidence);
            reply = operate(*privateLessons_, scope, repository->checkout, turn, action, payload);
            privateLessons_->resumeCleanup();
            fence = grantFence(*privateLessons_, scope);
        }
        if (reply.references.isEmpty()) {
            done(current() && localRepositoryScope_.current(owner, *repository) ? reply.json
                                                                                : unavailable());
            return;
        }

        probePrivateMemoryAccount([this, self, reply = std::move(reply), done = std::move(done),
                                   scope, current, owner, repository, fence, admission, evidence,
                                   turn](const QString& verified) {
            if (!self)
                return;
            if (verified != scope.account || !current() ||
                !localRepositoryScope_.current(owner, *repository)) {
                done(unavailable());
                return;
            }
            QScopedValueRollback currentGuard(privateMemoryCurrent_, admission);
            QScopedValueRollback evidenceGuard(privateMemoryEvidence_, evidence);
            const auto receipts =
                reply.recall ? privateLessons_->receipts(scope, turn) : QList<memory::Receipt>{};
            const bool valid =
                grantFence(*privateLessons_, scope) == fence &&
                std::all_of(reply.references.cbegin(), reply.references.cend(),
                            [&](const auto& version) {
                                if (!reply.recall)
                                    return privateLessons_->preview(scope, version).has_value();
                                return std::any_of(receipts.cbegin(), receipts.cend(),
                                                   [&](const auto& receipt) {
                                                       return receipt.version == version;
                                                   });
                            });
            done(valid && current() && localRepositoryScope_.current(owner, *repository)
                     ? reply.json
                     : unavailable());
        });
    });
}

} // namespace faifocode::daemon
