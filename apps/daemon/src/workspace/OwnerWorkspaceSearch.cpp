#include "workspace/OwnerWorkspaceSearch.h"

#include "workspace/PinnedWorktree.h"
#include "workspace/WorkspaceSearch.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>

#include <algorithm>
#include <atomic>
#include <utility>

namespace faifocode::daemon {
namespace {

// A page closes here. One more item (at most matchesPerItem previews) still fits the 1 MiB frame.
constexpr qint64 pageBytes = 256 * 1024;
// Matches of one file sent together; a file with more is sent in several items.
constexpr qsizetype matchesPerItem = 100;
constexpr qsizetype maximumTextLength = 4096;
constexpr qsizetype maximumOpenFiles = 2000;
constexpr int workerThreads = 4;

QJsonObject failed(const QString& code, const QString& message) {
    return {{"ok", false}, {"error_code", code}, {"error_message", message}};
}

QJsonObject unknownSearch() {
    return failed("search_expired", "The search is no longer running on this machine. Search "
                                    "again.");
}

qint64 encodedBytes(const QJsonObject& item) {
    return QJsonDocument(item).toJson(QJsonDocument::Compact).size() + 1;
}

// At least what a path takes once JSON quotes and escapes it.
qint64 encodedBytes(const QString& path) {
    qint64 bytes = 3;
    for (const QChar character : path) {
        const auto code = character.unicode();
        bytes += code < 0x20 ? 6 : code == u'"' || code == u'\\' ? 2 : code < 0x7f ? 1 : 3;
    }
    return bytes;
}

} // namespace

struct OwnerWorkspaceSearch::Search final {
    QString id;
    std::atomic_bool cancelled{false};
    std::atomic_bool waking{false};

    // Written by the worker, read by the host.
    QMutex mutex;
    QList<QJsonArray> pages;
    QJsonArray openPage;
    qint64 openPageBytes{0};
    qint64 bytes{0};
    bool finished{false};
    bool truncated{false};
    bool timedOut{false};

    // Host thread only.
    Reply waiting;
    qsizetype cursor{0};
    quint64 waitSerial{0};
    QElapsedTimer lastAsked;

    void closePage() {
        pages.append(std::exchange(openPage, {}));
        openPageBytes = 0;
    }
};

OwnerWorkspaceSearch::OwnerWorkspaceSearch(QObject* parent)
    : OwnerWorkspaceSearch(Limits{}, parent) {}

OwnerWorkspaceSearch::OwnerWorkspaceSearch(const Limits& limits, QObject* parent)
    : QObject(parent), limits_(limits) {
    workers_.setMaxThreadCount(workerThreads);
    workers_.setThreadPriority(QThread::LowPriority);
    idleTimer_.setInterval(std::max(1, limits_.idleMs / 4));
    connect(&idleTimer_, &QTimer::timeout, this, &OwnerWorkspaceSearch::dropIdle);
}

OwnerWorkspaceSearch::~OwnerWorkspaceSearch() {
    for (const auto& search : std::as_const(searches_))
        search->cancelled = true;
    workers_.clear();
    workers_.waitForDone();
}

bool OwnerWorkspaceSearch::handles(const QString& type) {
    return type.startsWith(QStringLiteral("search."));
}

void OwnerWorkspaceSearch::handle(const QString& type, const QJsonObject& payload,
                                  const QStringList& roots, Reply done) {
    if (type == "search.start") {
        done(start(payload, roots));
    } else if (type == "search.next") {
        next(payload, std::move(done));
    } else if (type == "search.cancel") {
        cancel(payload.value("search_id").toString());
        done({{"ok", true}});
    } else {
        done(failed("unknown_operation", "Unknown search operation."));
    }
}

QJsonObject OwnerWorkspaceSearch::start(const QJsonObject& payload, const QStringList& roots) {
    const QString id = payload.value("search_id").toString();
    if (id.isEmpty() || id.size() > 64)
        return failed("invalid_search", "The search has no usable identifier.");
    // The request was replayed after a reconnect: the search it began is still there.
    if (searches_.contains(id))
        return {{"ok", true}};

    const QString supplied = payload.value("path").toString();
    if (!QDir::isAbsolutePath(supplied) || supplied.contains(QChar(0)))
        return failed("invalid_path", "Enter an absolute path on this machine.");
    const QString root = QFileInfo(supplied).canonicalFilePath();
    // Roots are registered canonical. One that resolves elsewhere now was replaced by a link, so
    // it is compared as registered, never resolved again.
    const auto worktree = roots.contains(root) ? PinnedWorktree::open(root) : nullptr;
    if (!worktree)
        return failed("outside_workspace", "Search needs a repository added on this machine.");

    const QString kind = payload.value("kind").toString();
    if (kind != "files" && kind != "text")
        return failed("invalid_search", "Unknown kind of search.");

    WorkspaceSearchOptions options;
    QRegularExpression expression;
    QSet<QString> openFiles;
    if (kind == "text") {
        options = {.query = payload.value("query").toString(),
                   .matchCase = payload.value("match_case").toBool(),
                   .wholeWord = payload.value("whole_word").toBool(),
                   .regex = payload.value("regex").toBool(),
                   .includePatterns = payload.value("include").toString()};
        const auto names = payload.value("open_files").toArray();
        if (options.query.size() > maximumTextLength ||
            options.includePatterns.size() > maximumTextLength || names.size() > maximumOpenFiles)
            return failed("invalid_search", "The search is too long.");
        QString error;
        expression = buildSearchExpression(options, &error);
        if (!error.isEmpty())
            return failed("invalid_pattern", error);
        for (const auto& name : names)
            openFiles.insert(name.toString());
    }

    if (searches_.size() >= limits_.searches) {
        // One that ended is only kept for a replayed request; it makes room first.
        for (auto it = searches_.begin(); it != searches_.end(); ++it) {
            QMutexLocker lock(&(*it)->mutex);
            const bool ended = (*it)->finished && !(*it)->waiting;
            lock.unlock();
            if (ended) {
                searches_.erase(it);
                break;
            }
        }
        if (searches_.size() >= limits_.searches)
            return failed("search_busy", "Too many searches are running on this machine. Try "
                                         "again.");
    }

    const auto search = std::make_shared<Search>();
    search->id = id;
    search->lastAsked.start();
    searches_.insert(id, search);
    if (!idleTimer_.isActive())
        idleTimer_.start();
    QTimer::singleShot(limits_.runMs, this, [this, weak = std::weak_ptr<Search>(search)] {
        if (const auto running = weak.lock())
            expire(running);
    });

    const int files = std::clamp(payload.value("maximum_files").toInt(defaultWorkspaceFileLimit), 1,
                                 limits_.files);
    // The destructor waits for the workers, so `this` outlives them.
    workers_.start([this, search, root, worktree, kind, files, options, expression, openFiles,
                    onListed = listedForTest_] {
        auto listed = collectWorkspaceFiles(root, files, &search->cancelled, limits_.listingBytes);
        // The listing goes by path. If that path leads elsewhere by now, so may the names.
        if (!worktree->inPlace())
            listed = {.relativePaths = {}, .truncated = true};
        if (onListed)
            onListed();
        if (kind == "files") {
            for (const auto& path : listed.relativePaths) {
                if (search->cancelled)
                    break;
                append(search, path, encodedBytes(path));
            }
            finish(search, listed.truncated);
            return;
        }

        int remaining = limits_.matches;
        bool truncated = listed.truncated;
        const auto report = [this, &search](const WorkspaceSearchFileResult& file) {
            for (qsizetype first = 0; first < file.matches.size(); first += matchesPerItem) {
                QJsonArray matches;
                const auto last = std::min(first + matchesPerItem, file.matches.size());
                for (qsizetype index = first; index < last; ++index) {
                    const auto& match = file.matches.at(index);
                    matches.append(
                        QJsonArray{match.line, match.column, match.length, match.preview});
                }
                QJsonObject item{{"path", file.relativePath}, {"matches", matches}};
                if (last < file.matches.size())
                    item.insert("more", true);
                append(search, item, encodedBytes(item));
            }
        };
        const auto read = [&worktree](const QString& path, QString* text) {
            QByteArray bytes;
            return worktree->read(path, maximumSearchFileBytes, &bytes) &&
                   decodeSearchableText(bytes, text);
        };
        const auto searchFiles = [&](const QStringList& paths) {
            if (paths.isEmpty() || remaining <= 0)
                return;
            const auto summary = searchWorkspaceFiles(root, {paths, false}, options, expression, {},
                                                      &search->cancelled, report, remaining, read);
            remaining -= summary.matchCount;
            truncated = truncated || summary.truncated;
        };
        // A file open in the window is named in its place, not read: the window searches the
        // text its tab holds.
        QStringList between;
        for (const auto& path : listed.relativePaths) {
            if (search->cancelled || remaining <= 0)
                break;
            if (!openFiles.contains(path)) {
                between.append(path);
                continue;
            }
            searchFiles(std::exchange(between, {}));
            if (matchesIncludePatterns(path, options.includePatterns)) {
                const QJsonObject item{{"path", path}, {"open", true}};
                append(search, item, encodedBytes(item));
            }
        }
        searchFiles(between);
        finish(search, truncated);
    });
    return {{"ok", true}};
}

void OwnerWorkspaceSearch::next(const QJsonObject& payload, Reply done) {
    const auto search = searches_.value(payload.value("search_id").toString());
    if (!search) {
        done(unknownSearch());
        return;
    }
    const qsizetype cursor = payload.value("cursor").toInteger(-1);
    {
        const QMutexLocker lock(&search->mutex);
        // Only the last page handed out can be asked for again.
        if (cursor < 0 || cursor > search->pages.size() || cursor + 1 < search->cursor) {
            done(failed("invalid_cursor", "The search has no such page."));
            return;
        }
        for (qsizetype index = std::max<qsizetype>(0, search->cursor - 1); index < cursor; ++index)
            search->pages[index] = {};
    }
    // A replayed request replaces the one whose answer was lost.
    if (const auto replaced = std::exchange(search->waiting, std::move(done)))
        replaced(failed("search_replaced", "The search was asked for again."));
    search->cursor = cursor;
    search->lastAsked.restart();
    answer(search);
    if (!search->waiting)
        return;
    QTimer::singleShot(limits_.waitMs, this, [this, search, serial = ++search->waitSerial] {
        if (search->waiting && search->waitSerial == serial)
            answer(search, true);
    });
}

void OwnerWorkspaceSearch::answer(const SearchPointer& search, const bool evenIfEmpty) {
    if (!search->waiting)
        return;
    QJsonObject reply{{"ok", true}};
    {
        const QMutexLocker lock(&search->mutex);
        if (search->cursor == search->pages.size() && !search->openPage.isEmpty())
            search->closePage();
        const bool found = search->cursor < search->pages.size();
        if (!found && !search->finished && !evenIfEmpty)
            return;
        const qsizetype following = search->cursor + (found ? 1 : 0);
        const bool complete =
            search->finished && following == search->pages.size() && search->openPage.isEmpty();
        reply.insert("items", found ? search->pages.at(search->cursor) : QJsonArray{});
        reply.insert("cursor", following);
        reply.insert("done", complete);
        if (complete) {
            reply.insert("truncated", search->truncated);
            reply.insert("timed_out", search->timedOut);
        }
        search->cursor = following;
    }
    search->lastAsked.restart();
    std::exchange(search->waiting, {})(reply);
}

void OwnerWorkspaceSearch::cancel(const QString& id) {
    const auto search = searches_.take(id);
    if (!search)
        return;
    search->cancelled = true;
    if (const auto waiting = std::exchange(search->waiting, {}))
        waiting(failed("search_cancelled", "The search was cancelled."));
}

void OwnerWorkspaceSearch::expire(const SearchPointer& search) {
    {
        // Ended here, not by the worker, which may be inside one long match.
        const QMutexLocker lock(&search->mutex);
        if (search->finished)
            return;
        search->finished = search->truncated = search->timedOut = true;
    }
    search->cancelled = true;
    answer(search);
}

void OwnerWorkspaceSearch::dropIdle() {
    for (auto it = searches_.begin(); it != searches_.end();) {
        if (!(*it)->waiting && (*it)->lastAsked.hasExpired(limits_.idleMs)) {
            (*it)->cancelled = true;
            it = searches_.erase(it);
        } else {
            ++it;
        }
    }
    if (searches_.isEmpty())
        idleTimer_.stop();
}

void OwnerWorkspaceSearch::wake(const SearchPointer& search) {
    if (!search->waking.exchange(true))
        QMetaObject::invokeMethod(
            this,
            [this, search] {
                search->waking = false;
                answer(search);
            },
            Qt::QueuedConnection);
}

void OwnerWorkspaceSearch::append(const SearchPointer& search, const QJsonValue& item,
                                  const qint64 bytes) {
    {
        const QMutexLocker lock(&search->mutex);
        if (search->finished || search->cancelled)
            return;
        if (search->bytes + bytes > limits_.resultBytes) {
            search->truncated = true;
            search->cancelled = true;
            return;
        }
        if (!search->openPage.isEmpty() && search->openPageBytes + bytes > pageBytes)
            search->closePage();
        search->openPage.append(item);
        search->openPageBytes += bytes;
        search->bytes += bytes;
    }
    wake(search);
}

void OwnerWorkspaceSearch::finish(const SearchPointer& search, const bool truncated) {
    {
        const QMutexLocker lock(&search->mutex);
        search->truncated = search->truncated || truncated;
        search->finished = true;
    }
    wake(search);
}

} // namespace faifocode::daemon
