#include "runtime/SessionHost.h"

#include "ProcessEnvironment.h"
#include "SidebarRepository.h"
#include "runtime/ApprovalBroker.h"
#include "storage/RecordedReadEvidence.h"
#include "workspace/ReadOnlyWorkspaceFiles.h"
#include "workspace/WorkspaceExposure.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextBlock>
#include <QTextDocument>
#include <QThreadPool>
#include <QUrl>
#include <algorithm>

namespace faifocode::daemon {
namespace {

QJsonObject failure(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

// The files an agent reply links, as clean paths: absolute links as written, relative ones
// against the recorded checkout. Use Qt's Markdown parser, as the transcript does, rather
// than guessing which parenthesized strings are links. Never load document resources.
QStringList markdownLinkedPaths(const QString& markdown, const QString& recordedRoot) {
    QStringList linked;
    if (markdown.isEmpty())
        return linked;
    class LinkDocument final : public QTextDocument {
        QVariant loadResource(int, const QUrl&) override { return {}; }
    } document;
    document.setMarkdown(markdown,
                         QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) |
                             QTextDocument::MarkdownNoHTML);
    static const QRegularExpression position(QStringLiteral(R"((:\d+){1,2}$)"));
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        for (auto fragment = block.begin(); !fragment.atEnd(); ++fragment) {
            const auto format = fragment.fragment().charFormat();
            if (!format.isAnchor() || format.isImageFormat())
                continue;
            auto destination = format.anchorHref();
            destination.remove(position);
            const QUrl url(destination);
            if (!url.isValid() || !url.host().isEmpty() ||
                (!url.scheme().isEmpty() && !url.isLocalFile() &&
                 !QDir::isAbsolutePath(destination)))
                continue;
            const auto linkedPath = url.isLocalFile() ? url.toLocalFile()
                                    : !url.scheme().isEmpty()
                                        ? QUrl::fromPercentEncoding(destination.toUtf8())
                                        : url.path(QUrl::FullyDecoded);
            if (linkedPath.isEmpty())
                continue;
            const auto clean = QDir::cleanPath(linkedPath);
            if (QDir::isAbsolutePath(clean))
                linked.append(clean);
            else if (clean != ".." && !clean.startsWith("../"))
                linked.append(QDir(recordedRoot).filePath(clean));
        }
    }
    return linked;
}

// A reply's link opens a file outside the checkout read-only on a paired phone, except
// credentials: the workspace secret names anywhere in the path, and anything inside a
// hidden folder of the home directory (~/.ssh, ~/.aws, ~/.config, ...).
bool linkMayExposeFile(const QString& canonical) {
    if (workspace_exposure::isSecretPath(canonical))
        return false;
    const auto home = QFileInfo(QDir::homePath()).canonicalFilePath();
    if (!home.isEmpty() && canonical.startsWith(home + u'/') &&
        canonical.mid(home.size() + 1).startsWith(u'.'))
        return false;
    return true;
}

QByteArray git(const QString& directory, const QStringList& arguments) {
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (executable.isEmpty())
        return {};
    QProcess process;
    auto environment = tool_locations::processEnvironment();
    for (const QString& key : environment.keys()) {
        if (key.startsWith(QStringLiteral("GIT_")))
            environment.remove(key);
    }
    environment.insert(QStringLiteral("GIT_OPTIONAL_LOCKS"), QStringLiteral("0"));
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(directory);
    process.start(executable, arguments);
    if (!process.waitForFinished(2000)) {
        process.kill();
        process.waitForFinished(1000);
        return {};
    }
    const auto output = process.readAllStandardOutput();
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 ||
        output.size() > 1024 * 1024)
        return {};
    return output;
}

// Git follows a `.git` that is a junction, and then names both the common directory and the main
// checkout after where it leads. The checkout that holds that junction, or empty when none does.
QString checkoutBehindGitJunction(const QString& directory) {
    const auto repository = discoverSidebarRepository(directory);
    if (!repository || repository->isEmpty() ||
        !QFileInfo(QDir(*repository).filePath(QStringLiteral(".git"))).isJunction())
        return {};
    return *repository;
}

QString gitJunctionTarget(const QString& checkout) {
    return followJunctions(QDir(checkout).filePath(QStringLiteral(".git")));
}

QString commonDirectory(const QString& directory) {
    // An empty directory would run Git in the daemon's own working directory.
    if (directory.isEmpty())
        return {};
    auto output = git(directory, {"rev-parse", "--path-format=absolute", "--git-common-dir"});
    if (output.endsWith('\n'))
        output.chop(1);
    if (output.isEmpty())
        return {};
    const auto common =
        followGitDirectory(QFileInfo(QString::fromUtf8(output)).canonicalFilePath());
    if (QFileInfo(common).fileName() == ".git")
        return common;
    const auto checkout = checkoutBehindGitJunction(directory);
    if (checkout.isEmpty() || gitJunctionTarget(checkout).compare(common, Qt::CaseInsensitive) != 0)
        return common;
    return QDir(checkout).filePath(QStringLiteral(".git"));
}

QJsonArray worktrees(const QString& root) {
    const auto output = git(root, {"worktree", "list", "--porcelain", "-z"});
    QJsonArray result;
    QJsonObject entry;
    bool unavailable = false;
    for (const auto& field : output.split('\0')) {
        if (field.isEmpty()) {
            if (!entry.isEmpty() && !unavailable &&
                QFileInfo(entry.value("worktree_path").toString()).isDir())
                result.append(entry);
            entry = {};
            unavailable = false;
        } else if (field.startsWith("worktree ")) {
            entry.insert("worktree_path",
                         QFileInfo(QString::fromUtf8(field.mid(9))).canonicalFilePath());
        } else if (field.startsWith("branch ")) {
            entry.insert("branch", QString::fromUtf8(field.mid(7)));
        } else if (field == "detached") {
            entry.insert("detached", true);
        } else if (field == "bare" || field.startsWith("prunable")) {
            unavailable = true;
        }
    }
    if (const auto checkout = checkoutBehindGitJunction(root); !checkout.isEmpty()) {
        const auto target = gitJunctionTarget(checkout);
        for (qsizetype i = 0; i < result.size(); ++i) {
            auto listed = result.at(i).toObject();
            if (listed.value("worktree_path").toString().compare(target, Qt::CaseInsensitive) ==
                0) {
                listed.insert("worktree_path", checkout);
                result.replace(i, listed);
            }
        }
    }
    return result;
}

bool isMissingFromRecordedCheckout(const QString& selector, const QString& root) {
    // The selector is already validated and contained in the verified root. Find
    // the nearest existing ancestor without treating a broken link as a missing file.
    QFileInfo entry(selector);
    if (entry.exists() || entry.isSymLink())
        return false;
    for (auto parent = entry.absolutePath(); parent == root || parent.startsWith(root + u'/');) {
        entry.setFile(parent);
        if (entry.isSymLink())
            return false;
        if (entry.exists())
            return entry.isDir() && entry.canonicalFilePath() == parent;
        if (parent == root)
            return false;
        parent = entry.absolutePath();
    }
    return false;
}

// A relative path names a file in the event's checkout: the event only says which checkout
// that is. Returns the file's path there, a missing-file failure, or nothing when the path
// leaves the checkout, is not a regular file, or is Git's own.
QJsonObject checkoutFile(const QString& path, const QString& root) {
    const auto clean = QDir::cleanPath(path);
    if (root.isEmpty() || QDir::isAbsolutePath(path) || clean == "." || clean == ".." ||
        clean.startsWith("../"))
        return {};
    const auto lexical = QDir(root).filePath(clean);
    const auto canonical = QFileInfo(lexical).canonicalFilePath();
    if (canonical.isEmpty())
        return isMissingFromRecordedCheckout(lexical, root)
                   ? failure("resource_not_found", "The file is missing from its source worktree.")
                   : QJsonObject{};
    const auto relative = QDir(root).relativeFilePath(canonical);
    if (!canonical.startsWith(root + u'/') || !QFileInfo(canonical).isFile() ||
        relative.split('/').contains(".git", Qt::CaseInsensitive))
        return {};
    return {{"ok", true}, {"path", relative}};
}

} // namespace

QJsonObject SessionHost::resolveResource(const QJsonObject& request) {
    Session* session = nullptr;
    const auto rejected = checkedSession(request, &session);
    if (!rejected.isEmpty())
        return rejected;
    const auto input = request.value("payload").toObject();
    const auto cursor = input.value("event_cursor").toInteger(-1);
    const auto path = input.value("path").toString();
    if (cursor < 1 || input.value("event_cursor").toDouble() != double(cursor) || path.isEmpty() ||
        path.size() > 4096)
        return failure("resource_context_unknown", "The file has no verified source.");
    const auto events =
        journal_
            ->compactedEventsAfter(session->stored.id, session->stored.generation, cursor - 1, 1)
            .events;
    if (events.isEmpty() || events.first().toObject().value("cursor").toInteger() != cursor)
        return failure("resource_context_unknown", "The source event is unavailable.");
    const auto event = events.first().toObject();
    const auto payload =
        journal_->retainedEventPayload(session->stored.id, session->stored.generation, event);
    if (payload.isEmpty())
        return failure("resource_context_unknown", "The source event is unavailable.");
    const auto turnId = payload.value("turn_id").toString();
    const auto item = payload.value("item").toObject();
    const auto type = item.value("type").toString();
    const bool readActivity = type == "commandExecution" || recorded_read::isFileReadTool(item);
    const auto readPaths = event.value("event_type") == "item.completed" && readActivity
                               ? recorded_read::completedPaths(item)
                               : QStringList{};
    for (const auto& value : payload.value("resource_refs").toArray()) {
        if (readActivity)
            break;
        const auto reference = value.toObject();
        const auto revision = reference.value("context_revision").toInteger();
        const auto relative = reference.value("path").toString();
        if (revision < 1 || relative.isEmpty() || QDir::isAbsolutePath(relative) ||
            QDir::cleanPath(relative).startsWith("../"))
            continue;
        const auto root =
            journal_->transcriptCheckoutRoot(session->stored, revision, cursor, turnId);
        if (root.isEmpty() || (path != relative && path != QDir(root).filePath(relative)))
            continue;
        return {{"ok", true},
                {"event_cursor", cursor},
                {"path", relative},
                {"resource_context_revision", revision},
                {"worktree_path", root}};
    }
    auto revision = payload.value("context_revision").toInteger();
    const auto provider = payload.value("provider").toString();
    if (!payload.contains("context_revision") && !payload.contains("provenance") &&
        session->stored.contextRevision == 1 && event.value("event_type") == "item.completed" &&
        item.value("type") == "agentMessage" && (provider == "claude" || provider == "cursor")) {
        // Older canonical events predate per-turn stamping. Their only possible
        // context is the original checkout, and only while it has never changed.
        revision = 1;
    }
    const auto recordedRoot =
        journal_->transcriptCheckoutRoot(session->stored, revision, cursor, turnId, readActivity);
    if (recordedRoot.isEmpty())
        return failure("resource_context_unknown", "The source event has no verified context.");
    if (auto found = checkoutFile(path, recordedRoot); !found.isEmpty()) {
        if (found.value("ok").toBool()) {
            found.insert("event_cursor", cursor);
            found.insert("resource_context_revision", revision);
            found.insert("worktree_path", recordedRoot);
        }
        return found;
    }
    if (readActivity && readPaths.isEmpty())
        return failure("resource_context_unknown", "The file has no verified read evidence.");

    // An outside link grants one file, scoped to the origin conversation's recorded context.
    // In particular, it never enrolls the file's parent as a workspace.
    const auto canonical = ReadOnlyWorkspaceFiles::canonicalRecordedFile(path);
    const bool reportedOutside =
        !readActivity ||
        std::any_of(readPaths.cbegin(), readPaths.cend(), [&](const QString& candidate) {
            return !canonical.isEmpty() &&
                   ReadOnlyWorkspaceFiles::canonicalRecordedFile(candidate) == canonical;
        });
    // A completed reply that links the file also grants it, so a phone opens what the
    // agent points at as the desktop does.
    const auto linksFile = [&] {
        if (readActivity || type != "agentMessage" ||
            event.value("event_type") != "item.completed" || !linkMayExposeFile(canonical) ||
            !journal_->ownsResourceEvent(session->stored.id, session->stored.generation, cursor))
            return false;
        const auto linked = markdownLinkedPaths(item.value("text").toString(), recordedRoot);
        return std::any_of(linked.cbegin(), linked.cend(), [&](const QString& candidate) {
            return ReadOnlyWorkspaceFiles::canonicalRecordedFile(candidate) == canonical;
        });
    };
    if (reportedOutside && !canonical.isEmpty() && !canonical.startsWith(recordedRoot + u'/') &&
        (journal_->recordsCompletedFileAccess(session->stored.id, session->stored.generation,
                                              canonical) ||
         linksFile())) {
        return {{"ok", true},
                {"event_cursor", cursor},
                {"path", QFileInfo(canonical).fileName()},
                {"resource_context_revision", revision},
                {"worktree_path", recordedRoot},
                {"external_file", canonical}};
    }

    if (readActivity) {
        const auto requested = ReadOnlyWorkspaceFiles::recordedFileSelector(
            QDir::isAbsolutePath(path) ? path : QDir(recordedRoot).filePath(path));
        for (const auto& candidate : readPaths) {
            // Compare the same lexical selector for the request and journal evidence,
            // then verify the original evidence on disk without following an alias.
            const auto selector = ReadOnlyWorkspaceFiles::recordedFileSelector(candidate);
            if (selector != requested || !selector.startsWith(recordedRoot + u'/'))
                continue;
            if (ReadOnlyWorkspaceFiles::canonicalRecordedFile(candidate) != selector) {
                if (isMissingFromRecordedCheckout(selector, recordedRoot))
                    return failure("resource_not_found",
                                   "The file is missing from its source worktree.");
                continue;
            }
            return {{"ok", true},
                    {"event_cursor", cursor},
                    {"path", QDir(recordedRoot).relativeFilePath(selector)},
                    {"resource_context_revision", revision},
                    {"worktree_path", recordedRoot}};
        }
        return failure("resource_context_unknown", "The file has no verified read evidence.");
    }

    QStringList reported;
    for (const auto& value : item.value("changes").toArray())
        reported.append(value.toObject().value("path").toString());
    if (type == "agentMessage")
        reported.append(markdownLinkedPaths(item.value("text").toString(), recordedRoot));
    const auto tool = item.value("tool").toString(item.value("name").toString()).toLower();
    const bool fileTool =
        QStringList{"write", "write_file", "edit", "edit_file", "multiedit", "notebookedit"}
            .contains(tool);
    if (fileTool || type == "fileChange") {
        QList<QJsonObject> inputs{item};
        for (const auto& key : {"arguments", "input"}) {
            const auto value = item.value(key);
            inputs.append(value.isObject()
                              ? value.toObject()
                              : QJsonDocument::fromJson(value.toString().toUtf8()).object());
        }
        for (const auto& input : inputs)
            for (const auto& key : {"path", "file_path", "notebook_path"})
                reported.append(input.value(key).toString());
    }
    for (const auto& candidate : reported) {
        if (!QDir::isAbsolutePath(candidate) || QDir::cleanPath(candidate) != candidate)
            continue;
        // The recorded root is canonical, but a link may spell it through a system
        // alias such as /var on macOS. Check containment on the actual destination.
        const auto canonical = QFileInfo(candidate).canonicalFilePath();
        if (canonical.isEmpty() && candidate.startsWith(recordedRoot + u'/') &&
            (path == candidate || path == QDir(recordedRoot).relativeFilePath(candidate)))
            return failure("resource_not_found", "The file is missing from its source worktree.");
        if (!canonical.startsWith(recordedRoot + u'/'))
            continue;
        const auto relative = QDir(recordedRoot).relativeFilePath(canonical);
        if ((path == candidate || path == canonical || path == relative) &&
            !relative.split('/').contains(".git", Qt::CaseInsensitive))
            return {{"ok", true},
                    {"event_cursor", cursor},
                    {"path", relative},
                    {"resource_context_revision", revision},
                    {"worktree_path", recordedRoot}};
    }
    return failure("resource_context_unknown", "The file has no verified source.");
}

// A conversation outlives its checkout. Use the recorded repository only to list
// replacements; never silently change where a user's next turn executes.
QString SessionHost::worktreeCatalogRoot(const Session& session) const {
    const auto path = session.stored.worktreePath;
    const auto recorded = followJunctions(journal_->worktreeRepositories().value(path));
    const auto common = QFileInfo(path).isDir() ? commonDirectory(path) : QString{};
    if (!common.isEmpty() &&
        (recorded.isEmpty() || common == QDir(recorded).filePath(QStringLiteral(".git")))) {
        if (QFileInfo(common).fileName() == ".git") {
            journal_->rememberWorktree(path);
            journal_->rememberWorktreeRepository(path, QFileInfo(common).absolutePath());
        }
        return path;
    }
    return !recorded.isEmpty() &&
                   commonDirectory(recorded) == QDir(recorded).filePath(QStringLiteral(".git"))
               ? recorded
               : QString{};
}

void SessionHost::rememberRepositoryIdentity(const QString& worktree) {
    if (!QFileInfo(worktree).isDir() || !journal_->worktreeRepositories().value(worktree).isEmpty())
        return;
    QThreadPool::globalInstance()->start([guard = QPointer<SessionHost>(this), worktree] {
        const QString common = commonDirectory(worktree);
        if (QFileInfo(common).fileName() != ".git")
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, worktree, common] {
                guard->journal_->rememberWorktree(worktree);
                guard->journal_->rememberWorktreeRepository(worktree,
                                                            QFileInfo(common).absolutePath());
            },
            Qt::QueuedConnection);
    });
}

std::optional<QString> SessionHost::sidebarRepositoryAtCreation(const QString& path) const {
    return discoverSidebarRepository(path);
}

SessionHost::WorktreeListing SessionHost::readWorktreeListing(const QString& sessionWorktree,
                                                              const QString& recordedRoot,
                                                              const QString& requested) {
    WorktreeListing listing;
    listing.sessionWorktree = sessionWorktree;
    listing.recordedRoot = recordedRoot;
    listing.requested = requested;
    listing.sessionExists = QFileInfo(sessionWorktree).isDir();
    // worktreeCatalogRoot, without the journal: a conversation outlives its checkout.
    if (listing.sessionExists)
        listing.sessionCommon = commonDirectory(sessionWorktree);
    // A different repository can occupy the same directory after a move or removal.
    if (!recordedRoot.isEmpty() &&
        listing.sessionCommon != QDir(recordedRoot).filePath(QStringLiteral(".git")))
        listing.sessionExists = false;
    if (listing.sessionExists) {
        listing.sessionCatalogRoot = sessionWorktree;
        listing.sessionCatalogCommon = listing.sessionCommon;
    } else if (!recordedRoot.isEmpty()) {
        listing.sessionCatalogCommon = commonDirectory(recordedRoot);
        if (listing.sessionCatalogCommon == QDir(recordedRoot).filePath(QStringLiteral(".git")))
            listing.sessionCatalogRoot = recordedRoot;
        else
            listing.sessionCatalogCommon.clear();
    }
    listing.catalogRoot =
        requested.isEmpty() ? listing.sessionCatalogRoot : normalizedWorktree(requested);
    listing.catalogCommon =
        requested.isEmpty() ? listing.sessionCatalogCommon : commonDirectory(listing.catalogRoot);
    if (!listing.catalogRoot.isEmpty() && (requested.isEmpty() || !listing.catalogCommon.isEmpty()))
        listing.entries = worktrees(listing.catalogRoot);
    // The folder may have been replaced since it was identified, and these are then another
    // repository's worktrees. Recorded under this one, they could never be listed again.
    if (!listing.entries.isEmpty() && commonDirectory(listing.catalogRoot) != listing.catalogCommon)
        listing.entries = {};
    return listing;
}

QJsonObject SessionHost::sessionWorktrees(const QJsonObject& request) {
    Session* session = nullptr;
    const auto rejected = checkedSession(request, &session);
    if (!rejected.isEmpty())
        return rejected;
    const auto payload = request.value("payload").toObject();
    const auto worktree = session->stored.worktreePath;
    const auto recorded = followJunctions(journal_->worktreeRepositories().value(worktree));
    const auto requested = payload.value("repository_path").toString();
    // A listing read before the conversation moved describes another checkout.
    const auto* prefetched = prefetchedWorktreeListing_;
    if (prefetched != nullptr && prefetched->sessionWorktree == worktree &&
        prefetched->recordedRoot == recorded && prefetched->requested == requested)
        return worktreePage(*session, payload, *prefetched);
    return worktreePage(*session, payload, readWorktreeListing(worktree, recorded, requested));
}

void SessionHost::sessionWorktreesDeferred(const QJsonObject& request, const QString& clientId,
                                           CommandCallback done) {
    const auto session = sessions_.constFind(request.value("session_id").toString());
    if (session == sessions_.cend()) {
        done(handleCommand(request, clientId));
        return;
    }
    const auto worktree = session->stored.worktreePath;
    const auto recorded = followJunctions(journal_->worktreeRepositories().value(worktree));
    const auto requested = request.value("payload").toObject().value("repository_path").toString();
    // Git lists the worktrees on the pool; handleCommand then answers with every check it
    // makes for any other command, using that listing when the conversation has not moved.
    worktreeListingReads_.start([guard = QPointer<SessionHost>(this), request, clientId,
                                 done = std::move(done), worktree, recorded, requested]() mutable {
        auto listing = readWorktreeListing(worktree, recorded, requested);
        QMetaObject::invokeMethod(
            guard,
            [guard, request, clientId, done = std::move(done),
             listing = std::move(listing)]() mutable {
                // The conversation moved while Git listed its old checkout: list where it is
                // now, again off this thread, rather than read Git here.
                const auto current =
                    guard->sessions_.constFind(request.value("session_id").toString());
                if (current != guard->sessions_.cend()) {
                    const auto now = current->stored.worktreePath;
                    const auto recordedNow =
                        followJunctions(guard->journal_->worktreeRepositories().value(now));
                    if (now != listing.sessionWorktree || recordedNow != listing.recordedRoot) {
                        guard->sessionWorktreesDeferred(request, clientId, std::move(done));
                        return;
                    }
                }
                guard->prefetchedWorktreeListing_ = &listing;
                const auto result = guard->handleCommand(request, clientId);
                guard->prefetchedWorktreeListing_ = nullptr;
                done(result);
            },
            Qt::QueuedConnection);
    });
}

QJsonObject SessionHost::worktreePage(Session& current, const QJsonObject& payload,
                                      const WorktreeListing& listing) {
    Session* const session = &current;
    // What worktreeCatalogRoot records for a checkout that exists.
    const auto rememberSessionRepository = [this, &listing] {
        if (listing.sessionExists && QFileInfo(listing.sessionCommon).fileName() == ".git") {
            journal_->rememberWorktree(listing.sessionWorktree);
            journal_->rememberWorktreeRepository(listing.sessionWorktree,
                                                 QFileInfo(listing.sessionCommon).absolutePath());
        }
    };
    // Trusted local IPC may list another repository's worktrees before choosing one
    // (ADR 0105). Cloud commands strip repository_path, so phones keep their catalog.
    const auto requested = listing.requested;
    if (requested.isEmpty())
        rememberSessionRepository();
    const auto catalogRoot = listing.catalogRoot;
    if (!requested.isEmpty() && (catalogRoot.isEmpty() || listing.catalogCommon.isEmpty()))
        return failure("invalid_repository", "Select a Git repository.");
    auto entries = listing.entries;
    if (entries.isEmpty())
        return failure("worktree_unavailable", "The repository's worktrees could not be read.");
    const auto touched =
        journal_->touchedWorktreePaths(session->stored.id, session->stored.generation);
    QList<QJsonObject> ranked;
    QString currentBranch;
    const auto search = payload.value("query").toString().trimmed();
    const auto common = listing.catalogCommon;
    const auto repositoryRoot =
        QFileInfo(common).fileName() == ".git" ? QFileInfo(common).absolutePath() : QString{};
    // Browsing does not enrol a repository: it joins the catalog, which phones see, only
    // once the conversation switches to it.
    // A conversation whose checkout is gone has no repository to compare with.
    if (!requested.isEmpty())
        rememberSessionRepository();
    const bool ownRepository = requested.isEmpty() || (!listing.sessionCatalogRoot.isEmpty() &&
                                                       common == listing.sessionCatalogCommon);
    for (const auto& value : entries) {
        auto entry = value.toObject();
        const auto path = entry.value("worktree_path").toString();
        if (ownRepository) {
            journal_->rememberWorktree(path);
            if (!repositoryRoot.isEmpty())
                journal_->rememberWorktreeRepository(path, repositoryRoot);
        }
        auto branch = entry.value("branch").toString();
        branch.remove(0, branch.startsWith("refs/heads/") ? 11 : 0);
        entry.insert("branch", branch.isEmpty() ? QFileInfo(path).fileName() : branch);
        entry.insert("model_touched", touched.contains(path));
        // The repository's main worktree, marked "Main" in the picker.
        entry.insert("main", !repositoryRoot.isEmpty() &&
                                 followJunctions(path) == followJunctions(repositoryRoot));
        if (listing.sessionExists &&
            path == QFileInfo(session->stored.worktreePath).canonicalFilePath())
            currentBranch = entry.value("branch").toString();
        if (search.isEmpty() || (branch + " " + path).contains(search, Qt::CaseInsensitive))
            ranked.append(entry);
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
        return a.value("model_touched").toBool() > b.value("model_touched").toBool();
    });
    const int offset = qMax(0, payload.value("offset").toInt());
    const int limit = qBound(1, payload.value("limit").toInt(20), 100);
    entries = {};
    for (int i = offset; i < qMin(offset + limit, int(ranked.size())); ++i)
        entries.append(ranked[i]);
    // Trusted local clients may browse every repository already enrolled with this daemon.
    // The cloud projection removes these host paths; phones use their granted catalog.
    QStringList repositories;
    for (const auto& stored : journal_->worktreeRepositories()) {
        const auto root = followJunctions(stored);
        if (!root.isEmpty() && QFileInfo(root).isDir() && !repositories.contains(root))
            repositories.append(root);
    }
    std::sort(repositories.begin(), repositories.end());
    return {{"ok", true},
            {"repositories", QJsonArray::fromStringList(repositories)},
            {"repository_path", repositoryRoot},
            {"total", ranked.size()},
            {"offset", offset},
            {"current_branch", currentBranch},
            {"current_model_touched",
             touched.contains(QFileInfo(session->stored.worktreePath).canonicalFilePath())},
            {"switch_available",
             (session->stored.adapter == "codex" || session->stored.adapter == "claude" ||
              !QFileInfo(session->stored.worktreePath).isDir()) &&
                 !(session->stored.adapter == "claude" && hasLiveBackgroundTasks(*session)) &&
                 !session->startingTurn && !session->interruptPending &&
                 (session->stored.state == "ready" || session->stored.state == "idle" ||
                  (session->stored.adapter == "codex" && session->stored.state == "running") ||
                  session->stored.state == "failed" || session->stored.state == "interrupted")},
            {"context_revision", session->stored.contextRevision},
            {"worktree_path", session->stored.worktreePath},
            {"worktrees", entries},
            {"contexts", journal_->sessionContexts(session->stored.id, session->stored.generation)},
            {"switch_supported", session->stored.adapter == "codex" ||
                                     session->stored.adapter == "claude" ||
                                     !QFileInfo(session->stored.worktreePath).isDir()}};
}

void SessionHost::recordWorktreeActivity(Session& session, const QString& type,
                                         const QJsonObject& payload, qint64 cursor) {
    const auto revision = payload.value("context_revision").toInteger();
    if (revision <= 0)
        return; // Never infer an origin for old/unknown provider turns.
    QString root;
    for (const auto& v : journal_->sessionContexts(session.stored.id, session.stored.generation)) {
        const auto c = v.toObject();
        if (c.value("context_revision").toInteger() == revision)
            root = c.value("worktree_path").toString();
    }
    if (root.isEmpty())
        return;
    if (type == "turn.started") {
        journal_->recordWorktreeActivity(session.stored, root, cursor);
        return;
    }
    if (type != "item.started" && type != "item.completed")
        return;
    const auto item = payload.value("item").toObject();
    QStringList paths;
    if (item.value("type") == "commandExecution")
        paths.append(item.value("cwd").toString());
    if (item.value("type") == "fileChange")
        for (const auto& v : item.value("changes").toArray())
            paths.append(v.toObject().value("path").toString());
    if (paths.isEmpty())
        return;
    const auto entries = worktreePaths_.checkouts(root);
    for (const auto& path : paths) {
        if (!QFileInfo(path).isAbsolute())
            continue;
        const auto canonical = QFileInfo(path).canonicalFilePath();
        if (canonical.isEmpty())
            continue;
        QString matched;
        for (const auto& candidate : entries) {
            if ((canonical == candidate || canonical.startsWith(candidate + '/')) &&
                candidate.size() > matched.size())
                matched = candidate;
        }
        if (!matched.isEmpty()) {
            journal_->recordWorktreeActivity(session.stored, matched, cursor);
            const bool succeeded =
                item.value("status") == "completed" &&
                (item.value("type") != "commandExecution" || item.value("exitCode").toInt(-1) == 0);
            // Never follow prose, a failed command, an old turn, or an unrelated repository.
            // Keep a manual choice made during this turn, and do not bounce back when a later
            // bookkeeping command uses the submitted cwd again.
            if (type == "item.completed" && succeeded && session.stored.adapter == "codex" &&
                !session.stored.turnId.isEmpty() &&
                payload.value("turn_id") == session.stored.turnId &&
                revision == session.worktreeFollowRevision &&
                session.stored.contextRevision == session.worktreeFollowRevision && matched != root)
                session.workingWorktree = matched;
        }
    }
}

QJsonObject SessionHost::switchWorktree(const QJsonObject& request) {
    Session* session = nullptr;
    QString target;
    if (const QJsonObject refused = switchRefusal(request, &session, &target); !refused.isEmpty())
        return refused;
    return finishSwitch(*session, target, worktreeFacts(target),
                        request.value("message_id").toString());
}

SessionHost::WorktreeFacts SessionHost::worktreeFacts(const QString& target) {
    WorktreeFacts facts;
    // Local IPC may choose another repository. Cloud commands reach this point only
    // after resolving a granted opaque catalog target; never trust a remote path.
    facts.repository = !commonDirectory(target).isEmpty();
    if (!facts.repository)
        return facts;
    for (const auto& entry : worktrees(target)) {
        if (entry.toObject().value("worktree_path").toString() != target)
            continue;
        facts.registered = true;
        facts.branch = entry.toObject().value("branch").toString();
    }
    if (facts.branch.startsWith("refs/heads/"))
        facts.branch.remove(0, 11);
    return facts;
}

QJsonObject SessionHost::finishSwitch(Session& session, const QString& target,
                                      const WorktreeFacts& facts, const QString& messageId) {
    if (!facts.repository)
        return failure("invalid_worktree", "The target must be a Git worktree.");
    if (!facts.registered)
        return failure("invalid_worktree", "Select a registered Git worktree root.");
    return moveSessionWorktree(session, target, messageId, facts.branch);
}

QJsonObject SessionHost::switchRefusal(const QJsonObject& request, Session** found,
                                       QString* targetPath) {
    Session* session = nullptr;
    const auto rejected = checkedSession(request, &session);
    if (!rejected.isEmpty())
        return rejected;
    *found = session;
    if (const auto* team = leaderIntegrationTeam(session->stored.id))
        return failure("team_integration_locked",
                       QStringLiteral("The team leader works on its own copy of the "
                                      "integration branch %1.")
                           .arg(team->integrationBranch));
    const auto payload = request.value("payload").toObject();
    if (payload.value("expected_context_revision").toInteger(-1) != session->stored.contextRevision)
        return failure("stale_context", "Refresh the conversation's execution context.");
    if (session->startingTurn || session->interruptPending || session->stored.state == "starting" ||
        session->stored.state == "waiting_for_input" || session->stored.state == "stopping" ||
        !approvals_->pendingPage(session->stored.id, session->stored.generation)
             .value("pending_approvals")
             .toArray()
             .isEmpty())
        return failure("session_busy", "Wait for startup or shutdown to finish, or answer the "
                                       "pending request before switching.");
    // Claude's query is cwd-bound. Resume it only between turns and after its tasks end.
    if (session->stored.adapter == "claude" &&
        (session->stored.state == "running" || hasLiveBackgroundTasks(*session)))
        return failure("session_busy", "Wait for the Claude turn and background tasks to finish "
                                       "before switching worktrees.");
    // Cursor and Copilot start a fresh context in the new worktree (moveSessionWorktree), which
    // a running turn would lose.
    if (!resumesInAnotherWorktree(session->stored.adapter) && session->stored.state == "running")
        return failure("session_busy", "Wait for the turn to finish before switching worktrees.");
    const auto target = normalizedWorktree(payload.value("worktree_path").toString());
    if (target.isEmpty())
        return failure("invalid_worktree", "The target worktree does not exist.");
    *targetPath = target;
    return {};
}

QJsonObject SessionHost::moveSessionWorktree(Session& session, const QString& target,
                                             const QString& messageId,
                                             const std::optional<QString>& knownBranch) {
    if (workspaceWorktreeRemovalPending(target))
        return failure("repository_busy",
                       "This worktree is being removed. Choose another worktree.");
    const bool changed = target != session.stored.worktreePath;
    const auto revision = session.stored.contextRevision + (changed ? 1 : 0);
    QString branch = knownBranch.value_or(QString{});
    if (!knownBranch) {
        for (const auto& entry : worktrees(target)) {
            if (entry.toObject().value("worktree_path").toString() == target)
                branch = entry.toObject().value("branch").toString();
        }
        if (branch.startsWith("refs/heads/"))
            branch.remove(0, 11);
    }
    const QJsonObject result{{"ok", true},
                             {"current_branch", branch},
                             {"session_id", session.stored.id},
                             {"session_generation", session.stored.generation},
                             {"worktree_path", target},
                             {"context_revision", revision}};
    if (!changed)
        return result;
    QString error;
    const auto cursor =
        journal_->switchSessionWorktree(session.stored, target, messageId, result, &error);
    if (cursor < 0)
        return failure("journal_error", error);
    if (const auto repository = sidebarRepositoryAtCreation(target);
        repository && !repository->isEmpty() &&
        QFileInfo(QDir(*repository).filePath(QStringLiteral(".git"))).isDir()) {
        journal_->rememberWorktree(target);
        journal_->rememberWorktreeRepository(target, *repository);
    }
    session.stored.worktreePath = target;
    session.stored.contextRevision = revision;
    session.stored.lastCursor = cursor;
    // The current turn retains its submitted context. Resume the same thread with
    // the chosen cwd on the next turn; do not restart or interrupt the active turn.
    session.attachedToProvider = false;
    const auto events =
        journal_->eventsAfter(session.stored.id, session.stored.generation, cursor - 1, 1);
    if (!events.isEmpty())
        emit eventReady(events.first().toObject());
    if (!resumesInAnotherWorktree(session.stored.adapter)) {
        // A team decides at the next turn, when it knows the task the move was for.
        if (teams_ && teams_->managesContext(session.stored.id))
            session.contextWorktreePending = true;
        else
            startContextInWorktree(session);
    }
    return result;
}

QString SessionHost::executionDirectory(const Session& session) const {
    const auto checkout = session.stored.worktreePath;
    const auto recorded = followJunctions(journal_->worktreeRepositories().value(checkout));
    if (QFileInfo(checkout).isDir() &&
        (recorded.isEmpty() || sidebarRepositoryAtCreation(checkout) == recorded))
        return checkout;
    const auto root = worktreeCatalogRoot(session);
    if (!root.isEmpty())
        return root;
    QString path = QFileInfo(checkout).absolutePath();
    while (!path.isEmpty() && !QFileInfo(path).isDir()) {
        const auto parent = QFileInfo(path).absolutePath();
        if (parent == path)
            break;
        path = parent;
    }
    return QFileInfo(path).isDir() ? path : QDir::homePath();
}

void SessionHost::noteWorktreesBeforeTurn(Session& session) {
    session.worktreesBeforeTurn.clear();
    session.workingWorktree.clear();
    session.worktreeFollowRevision = session.stored.contextRevision;
    if (QFileInfo(session.stored.worktreePath).isDir())
        return;
    const auto root = worktreeCatalogRoot(session);
    for (const auto& entry : root.isEmpty() ? QJsonArray{} : worktrees(root))
        session.worktreesBeforeTurn.append(entry.toObject().value("worktree_path").toString());
}

void SessionHost::followRecreatedWorktree(Session& session) {
    const auto before = std::exchange(session.worktreesBeforeTurn, {});
    const auto used = std::exchange(session.workingWorktree, {});
    if (leaderIntegrationTeam(session.stored.id))
        return;
    if (session.worktreeFollowRevision != session.stored.contextRevision)
        return; // An explicit user selection takes precedence over tool activity.
    if (!used.isEmpty() && QFileInfo(used).isDir() &&
        commonDirectory(used) == commonDirectory(worktreeCatalogRoot(session))) {
        const auto moved = moveSessionWorktree(session, used, {});
        if (!moved.value("ok").toBool())
            qWarning("Unable to follow the working checkout: %s",
                     qUtf8Printable(moved.value("error_message").toString()));
        return;
    }
    if (QFileInfo(session.stored.worktreePath).isDir())
        return; // Recreated in place: the conversation already points at it.
    const auto root = worktreeCatalogRoot(session);
    if (root.isEmpty())
        return;
    // Prefer a checkout with the deleted one's folder name; otherwise the single worktree the
    // turn added. Several new ones are ambiguous and left to the user's worktree picker.
    const auto name = QFileInfo(session.stored.worktreePath).fileName();
    QString sameName;
    QStringList added;
    for (const auto& value : worktrees(root)) {
        const auto path = value.toObject().value("worktree_path").toString();
        if (path == root)
            continue;
        if (QFileInfo(path).fileName() == name)
            sameName = path;
        if (!before.isEmpty() && !before.contains(path))
            added.append(path);
    }
    const auto target = !sameName.isEmpty() ? sameName
                        : added.size() == 1 ? added.first()
                                            : QString{};
    if (target.isEmpty())
        return;
    const auto moved = moveSessionWorktree(session, target, {});
    if (!moved.value("ok").toBool())
        qWarning("Unable to follow the recreated worktree of %s: %s",
                 qUtf8Printable(session.stored.id),
                 qUtf8Printable(moved.value("error_message").toString()));
}

} // namespace faifocode::daemon
