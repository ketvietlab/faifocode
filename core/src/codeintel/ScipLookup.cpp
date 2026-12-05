#include "codeintel/ScipLookup.h"

#include "codeintel/LineMap.h"

#include <QDir>
#include <QFileInfo>

namespace ketplus::codeintel {
namespace {

// Git is asked again after this long, so a new commit or checkout is picked up.
constexpr qint64 repositoryTtlMs = 5000;

QString lineOf(const QByteArray& text, int line) {
    int start = 0;
    for (int i = 0; i < line; ++i) {
        start = text.indexOf('\n', start);
        if (start < 0)
            return {};
        ++start;
    }
    int end = text.indexOf('\n', start);
    if (end < 0)
        end = int(text.size());
    if (end > start && text.at(end - 1) == '\r')
        --end;
    return QString::fromUtf8(text.constData() + start, end - start);
}

} // namespace

ScipLookup::ScipLookup(QString storeRoot, std::chrono::milliseconds idleRelease)
    : store_(std::move(storeRoot)), idleRelease_(idleRelease) {
    clock_.start();
}

ScipLookup& ScipLookup::shared() {
    static ScipLookup lookup;
    return lookup;
}

QString ScipLookup::languageFor(const QString& filePath) {
    static const QStringList typescript{
        QStringLiteral("ts"), QStringLiteral("tsx"), QStringLiteral("mts"), QStringLiteral("cts"),
        QStringLiteral("js"), QStringLiteral("jsx"), QStringLiteral("mjs"), QStringLiteral("cjs")};
    if (typescript.contains(QFileInfo(filePath).suffix().toLower()))
        return QStringLiteral("typescript");
    return {};
}

std::optional<RepositoryState> ScipLookup::repositoryFor(const QString& filePath) {
    const QString directory = QFileInfo(filePath).absolutePath();
    {
        std::lock_guard lock(mutex_);
        const auto it = repositories_.constFind(directory);
        if (it != repositories_.cend() && clock_.elapsed() - it->readMs < repositoryTtlMs)
            return it->state;
    }
    auto state = readRepositoryState(filePath);
    if (!state)
        return std::nullopt;
    std::lock_guard lock(mutex_);
    repositories_.insert(directory, {*state, clock_.elapsed()});
    return state;
}

std::shared_ptr<ScipIndex> ScipLookup::indexAt(const QString& path) {
    {
        std::lock_guard lock(mutex_);
        auto it = indexes_.find(path);
        if (it != indexes_.end()) {
            it->lastUsedMs = clock_.elapsed();
            return it->index;
        }
    }
    QString error;
    std::shared_ptr<ScipIndex> index = ScipIndex::open(path, &error);
    if (!index)
        return nullptr;
    std::lock_guard lock(mutex_);
    indexes_.insert(path, {index, clock_.elapsed()});
    return index;
}

void ScipLookup::releaseIdle(bool all) {
    std::lock_guard lock(mutex_);
    const qint64 now = clock_.elapsed();
    for (auto it = indexes_.begin(); it != indexes_.end();) {
        if (all || now - it->lastUsedMs >= idleRelease_.count())
            it = indexes_.erase(it);
        else
            ++it;
    }
}

void ScipLookup::forgetRepositories() {
    std::lock_guard lock(mutex_);
    repositories_.clear();
}

int ScipLookup::openIndexCount() const {
    std::lock_guard lock(mutex_);
    return int(indexes_.size());
}

qint64 ScipLookup::openIndexBytes() const {
    std::lock_guard lock(mutex_);
    qint64 total = 0;
    for (const OpenIndex& open : indexes_)
        total += open.index->sizeBytes();
    return total;
}

ScipHoverResult ScipLookup::hoverAt(const QString& path, const QByteArray& buffer, int line,
                                    int utf16Column) {
    releaseIdle();
    // Git reports resolved paths (`/private/var` for `/var` on macOS).
    const QString canonical = QFileInfo(path).canonicalFilePath();
    const QString filePath = canonical.isEmpty() ? QFileInfo(path).absoluteFilePath() : canonical;
    ScipHoverResult result;
    const QString language = languageFor(filePath);
    const auto repository = repositoryFor(filePath);
    if (!repository || language.isEmpty()) {
        result.status = ScipHoverResult::Status::notInGit;
        return result;
    }
    result.projectRoot = projectRootFor(filePath, repository->worktreeRoot);
    const QString project = QDir(repository->worktreeRoot).relativeFilePath(result.projectRoot);
    const auto location =
        store_.find(*repository, project == QStringLiteral(".") ? QString() : project, language);
    if (!location) {
        result.status = ScipHoverResult::Status::noIndex;
        return result;
    }
    result.commit = location->manifest.commit;
    const auto index = indexAt(location->indexPath);
    if (!index) {
        result.status = ScipHoverResult::Status::noIndex;
        return result;
    }
    const std::string relativePath =
        QDir(result.projectRoot).relativeFilePath(filePath).toStdString();
    const auto document = index->document(relativePath);
    if (!document)
        return result;

    // The line the index knows for this one: the same when the buffer is what was indexed,
    // else found through a line diff against the indexed text.
    int indexedLine = line;
    const QByteArray recorded =
        location->manifest.files.value(QString::fromStdString(relativePath));
    if (recorded.isEmpty())
        return result; // changed while the indexer ran: positions are not trusted
    if (gitBlobId(buffer) != recorded) {
        result.stale = true;
        const auto indexed = store_.indexedSource(*location, *repository, recorded);
        if (!indexed)
            return result;
        const LineMap map(*indexed, buffer);
        const auto older = map.toOlder(line);
        if (!older)
            return result; // the line itself changed
        indexedLine = *older;
    }
    const int character =
        ScipIndex::characterFor(lineOf(buffer, line), utf16Column, document->encoding);
    const auto occurrence = index->occurrenceAt(relativePath, indexedLine, character);
    if (!occurrence)
        return result;
    auto symbol = index->symbolInformation(occurrence->symbol, relativePath);
    if (!symbol && occurrence->overrideDocumentation.empty())
        return result;
    ScipSymbol shown = symbol.value_or(ScipSymbol{});
    if (!occurrence->overrideDocumentation.empty())
        shown.documentation = occurrence->overrideDocumentation;
    result.content = scipHover(shown, QStringLiteral("typescript"));
    if (result.content.isEmpty())
        return result;
    if (result.stale) {
        result.content.footer =
            QStringLiteral("Indexed at %1; the file changed since").arg(result.commit.left(7));
    }
    result.status = ScipHoverResult::Status::found;
    return result;
}

} // namespace ketplus::codeintel
