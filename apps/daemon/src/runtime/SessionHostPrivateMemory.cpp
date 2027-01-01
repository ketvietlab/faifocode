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
    bool missing = false;
    const auto bytes = repository_facts::readTrackedWorkingFile(checkout, source.path, &missing);
    if (!bytes) {
        if (missing && repository_facts::inspectCheckout(checkout.root) == checkout)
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
            const auto saved = store.preview(scope, receipt.version);
            if (!saved)
                continue;
            const auto& source = saved->draft.source;
            item.insert("object_type", "summary");
            item.insert("source", QJsonObject{{"path", source.path},
                                              {"symbol", source.symbol},
                                              {"first_line", source.firstLine},
                                              {"line_count", source.lineCount}});
            item.insert("reasons", int(receipt.reasons));
            item.insert("estimated_tokens", receipt.estimatedTokens);
            item.insert("destination", QJsonObject{{"conversation", scope.conversation},
                                                   {"provider", "codex"},
                                                   {"account", scope.account}});
            item.insert("charged_tokens", 0);
            item.insert("outcome", "local_preview");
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
    auto process = [this, self, current, repository, owner, initial, sessionId, action, epoch,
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
        if (action == "start_turn") {
            const auto format = payload.value("format").toString();
            const auto requested = payload.value("selected").toArray();
            if ((format != "summary" && format != "evidence") || requested.isEmpty() ||
                requested.size() > 3 || (format == "evidence" && requested.size() != 1) ||
                pendingPrivateRecall_.contains(sessionId)) {
                done(unavailable());
                return;
            }
            QList<Version> versions;
            for (const auto& item : requested) {
                const auto value = item.toObject();
                versions.append({value.value("id").toString(), value.value("version").toInteger()});
            }
            QList<qint64> revisions;
            {
                QScopedValueRollback currentGuard(privateMemoryCurrent_, admission);
                QScopedValueRollback evidenceGuard(privateMemoryEvidence_, evidence);
                if (privateLessons_->selectSummaries(scope, turn, versions))
                    revisions = grantFence(*privateLessons_, scope);
            }
            if (revisions.isEmpty() || !current() ||
                !localRepositoryScope_.current(owner, *repository)) {
                done(unavailable());
                return;
            }
            QJsonObject input = payload.value("turn").toObject();
            input.insert("worktree_path", initial->worktreePath);
            input.insert("expected_context_revision", initial->contextRevision);
            input.remove("options");
            input.remove("desktop_retry");
            input.remove("schedule_id");
            input.remove("run_id");
            // Only the authenticated owner operation can create this request. Keep the
            // selected lesson references out of the normal request and journal.
            pendingPrivateRecall_.insert(
                sessionId,
                {owner, scope, turn, versions, revisions, initial->currentTurnSequence + 1,
                 initial->generation, initial->configurationRevision, epoch, format == "evidence"});
            auto result = startTurn({{"session_id", sessionId},
                                     {"session_generation", initial->generation},
                                     {"payload", input}},
                                    true);
            if (!result.value("ok").toBool())
                pendingPrivateRecall_.remove(sessionId);
            done(result);
            return;
        }
        if (action == "delivery_receipt") {
            const auto report = privateRecallReports_.constFind(sessionId);
            if (report == privateRecallReports_.cend() || report->request.scope != scope ||
                report->request.turn != initial->currentTurnSequence ||
                report->request.generation != initial->generation ||
                report->request.configuration != initial->configurationRevision ||
                report->request.accountEpoch != memoryAccountEpoch_) {
                done(unavailable());
                return;
            }
            QJsonArray sources;
            {
                QScopedValueRollback currentGuard(privateMemoryCurrent_, admission);
                QScopedValueRollback evidenceGuard(privateMemoryEvidence_, evidence);
                const auto selected =
                    grantFence(*privateLessons_, scope) == report->request.grantRevisions
                        ? privateLessons_->selectSummaries(scope, report->request.searchTurn,
                                                           report->request.versions)
                        : std::nullopt;
                if (selected) {
                    for (const auto& summary : *selected) {
                        auto item = versionJson(summary.receipt.version);
                        item.insert("path", summary.source.path);
                        item.insert("symbol", summary.source.symbol);
                        item.insert("reasons", int(summary.receipt.reasons));
                        sources.append(item);
                    }
                }
            }
            if (sources.isEmpty() || !current() ||
                !localRepositoryScope_.current(owner, *repository)) {
                done(unavailable());
                return;
            }
            if (report->charge > 0) {
                const auto live = sessions_.constFind(sessionId);
                const auto target = repositoryPrefixTarget(*live);
                if (!verifyPrivateRecallHistory(report->request, target,
                                                repositoryPrefixEvidence(target, {}))) {
                    done(unavailable());
                    return;
                }
            }
            done({{"ok", true},
                  {"object_type", report->request.excerpt ? "evidence" : "summary"},
                  {"sources", sources},
                  {"destination", QJsonObject{{"provider", "codex"},
                                              {"account", scope.account},
                                              {"conversation", scope.conversation}}},
                  {"outcome", report->outcome},
                  {"charged_tokens", report->charge},
                  {"answer", report->answer}});
            return;
        }
        Reply reply;
        QList<qint64> fence;
        {
            QScopedValueRollback currentGuard(privateMemoryCurrent_, admission);
            QScopedValueRollback evidenceGuard(privateMemoryEvidence_, evidence);
            reply = operate(*privateLessons_, scope, repository->checkout, turn, action, payload);
            if (reply.json.value("ok").toBool() && (action == "set_grant" || action == "edit" ||
                                                    action == "revoke" || action == "forget")) {
                const auto level = payload.value("level").toString();
                const auto affects = [&](const Scope& destination) {
                    if (destination.owner != scope.owner)
                        return false;
                    if (action != "set_grant")
                        return destination.conversation == scope.conversation;
                    if (level == "owner")
                        return true;
                    if (destination.machine != scope.machine)
                        return false;
                    if (level == "machine")
                        return true;
                    return destination.project == scope.project &&
                           (level == "project" || destination.conversation == scope.conversation);
                };
                pendingPrivateRecall_.removeIf(
                    [&](auto pending) { return affects(pending.value().scope); });
                privateRecallReports_.removeIf(
                    [&](auto report) { return affects(report.value().request.scope); });
                privateRecallExposures_.removeIf([&](auto exposure) {
                    return !exposure.value().isEmpty() &&
                           affects(exposure.value().first().request.scope);
                });
            }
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
    };
    if (action == "start_turn" || action == "delivery_receipt") {
        probePrivateMemoryAccount(
            [this, self, process = std::move(process)](const QString& initialAccount) mutable {
                if (!self)
                    return;
                if (initialAccount.isEmpty()) {
                    process({});
                    return;
                }
                probePrivateMemoryAccount([process = std::move(process),
                                           initialAccount](const QString& verified) mutable {
                    process(verified == initialAccount ? verified : QString{});
                });
            });
    } else {
        probePrivateMemoryAccount(std::move(process));
    }
}

void SessionHost::discardPendingPrivateRecall(const StoredSession& session) {
    const auto pending = pendingPrivateRecall_.find(session.id);
    if (pending != pendingPrivateRecall_.end() &&
        (pending->generation != session.generation || pending->turn <= session.currentTurnSequence))
        pendingPrivateRecall_.erase(pending);
}

std::optional<QList<memory::SelectedSummary>> SessionHost::resolvePrivateRecall(
    const PrivateRecallRequest& recall, const prefix_memory::RepositoryPrefixTarget& target,
    const prefix_memory::RepositoryPrefixEvidence& adapter, bool readExcerpt, bool retained) {
    const auto session = privateMemorySession(target.conversation);
    const auto& scope = recall.scope;
    if (!session || target.role != "chat" || target.conversation != scope.conversation ||
        session->contextRevision != scope.contextRevision ||
        session->configurationRevision != recall.configuration ||
        (retained ? target.turn < recall.turn : target.turn != recall.turn) ||
        target.generation != recall.generation || recall.accountEpoch != memoryAccountEpoch_ ||
        !recall.owner.current() || adapter.window.principal != scope.owner ||
        adapter.window.machine != scope.machine || adapter.window.repository != scope.project ||
        adapter.window.account != scope.account || adapter.window.adapter != "codex" ||
        adapter.window.thread != target.thread || adapter.destination.value("role") != "chat" ||
        adapter.destination.value("provider") != adapter.window.adapter ||
        adapter.destination.value("account") != adapter.window.account ||
        adapter.destination.value("model") != adapter.window.model)
        return {};
    const auto repository = localRepositoryScope_.resolve(recall.owner, target.checkout);
    if (!repository || repository->permissionRevision != scope.permissionRevision ||
        repository->repository != scope.project ||
        hash(repository->checkout.rootIdentity + '\0' + repository->checkout.gitIdentity) !=
            scope.worktree)
        return {};

    const std::function<bool(const Scope&)> admission = [&](const Scope& tested) {
        return tested == scope && recall.accountEpoch == memoryAccountEpoch_ &&
               localRepositoryScope_.current(recall.owner, *repository);
    };
    const std::function<Evidence(const Source&, bool)> evidence =
        [checkout = repository->checkout](const Source& source, bool excerpt) {
            return readSource(checkout, source, excerpt);
        };
    QScopedValueRollback currentGuard(privateMemoryCurrent_, admission);
    QScopedValueRollback evidenceGuard(privateMemoryEvidence_, evidence);
    if (grantFence(*privateLessons_, scope) != recall.grantRevisions)
        return {};
    auto selected = privateLessons_->selectSummaries(scope, recall.searchTurn, recall.versions);
    if (selected && readExcerpt) {
        auto& summary = selected->first();
        summary.text = privateLessons_->read(scope, recall.searchTurn, summary.receipt.version);
        if (summary.text.isEmpty())
            return {};
    }
    return selected;
}

bool SessionHost::verifyPrivateRecallHistory(
    const PrivateRecallRequest& recall, const prefix_memory::RepositoryPrefixTarget& target,
    const std::optional<prefix_memory::RepositoryPrefixEvidence>& evidence) {
    if (!evidence || !evidence->verifiedPrivateHistory || recall.turn != target.turn ||
        !recall.owner.current() || recall.scope.account != evidence->window.account)
        return false;
    const auto exposed = privateRecallExposures_.value(target.thread);
    return !exposed.isEmpty() &&
           std::all_of(exposed.cbegin(), exposed.cend(), [&](const auto& exposure) {
               return exposure.window == evidence->window &&
                      exposure.request.scope == recall.scope &&
                      resolvePrivateRecall(exposure.request, target, *evidence, false, true)
                          .has_value();
           });
}

} // namespace faifocode::daemon
