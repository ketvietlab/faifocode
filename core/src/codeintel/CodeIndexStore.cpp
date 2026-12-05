#include "codeintel/CodeIndexStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>

namespace ketplus::codeintel {
namespace {

std::optional<QByteArray> runGit(const QString& directory, const QStringList& arguments,
                                 int timeoutMs = 5000) {
    const QString git = QStandardPaths::findExecutable(QStringLiteral("git"));
    if (git.isEmpty())
        return std::nullopt;
    QProcess process;
    process.setWorkingDirectory(directory);
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start(git, arguments, QIODevice::ReadOnly);
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        return std::nullopt;
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return std::nullopt;
    return process.readAllStandardOutput();
}

QString sha256Hex(const QByteArray& data, int length) {
    return QString::fromLatin1(
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex().left(length));
}

bool isHexCommit(const QString& value) {
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{40}([0-9a-f]{24})?$"));
    return pattern.match(value).hasMatch();
}

qint64 directorySize(const QString& path) {
    qint64 total = 0;
    QDirIterator it(path, QDir::Files | QDir::Hidden | QDir::NoSymLinks,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        total += it.fileInfo().size();
    }
    return total;
}

} // namespace

std::optional<RepositoryState> readRepositoryState(const QString& filePath, int ancestorLimit) {
    const QString directory = QFileInfo(filePath).absolutePath();
    const auto output =
        runGit(directory, {QStringLiteral("rev-parse"), QStringLiteral("--show-toplevel"),
                           QStringLiteral("--git-common-dir"), QStringLiteral("HEAD")});
    if (!output)
        return std::nullopt;
    const QStringList lines =
        QString::fromUtf8(*output).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    if (lines.size() < 3 || !isHexCommit(lines.at(2).trimmed()))
        return std::nullopt;
    RepositoryState state;
    state.worktreeRoot = QDir::cleanPath(lines.at(0).trimmed());
    QString common = lines.at(1).trimmed();
    if (QDir::isRelativePath(common))
        common = QDir(directory).absoluteFilePath(common);
    state.commonDir = QFileInfo(common).canonicalFilePath();
    if (state.commonDir.isEmpty())
        state.commonDir = QDir::cleanPath(common);
    state.head = lines.at(2).trimmed();
    if (const auto revisions =
            runGit(directory, {QStringLiteral("rev-list"), QStringLiteral("--first-parent"),
                               QStringLiteral("--max-count=%1").arg(std::max(1, ancestorLimit)),
                               state.head})) {
        for (const QString& line : QString::fromUtf8(*revisions).split(QLatin1Char('\n'))) {
            if (isHexCommit(line.trimmed()))
                state.ancestors.append(line.trimmed());
        }
    }
    if (state.ancestors.isEmpty() || state.ancestors.first() != state.head)
        state.ancestors.prepend(state.head);
    return state;
}

QByteArray gitBlobId(const QByteArray& content) {
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData("blob " + QByteArray::number(content.size()));
    hash.addData(QByteArrayView("\0", 1));
    hash.addData(content);
    return hash.result().toHex();
}

QString projectRootFor(const QString& filePath, const QString& worktreeRoot) {
    const QString root = QDir::cleanPath(worktreeRoot);
    QDir directory = QFileInfo(filePath).absoluteDir();
    while (true) {
        const QString path = QDir::cleanPath(directory.absolutePath());
        for (const char* marker : {"tsconfig.json", "jsconfig.json", "package.json"}) {
            if (QFileInfo::exists(directory.filePath(QString::fromLatin1(marker))))
                return path;
        }
        if (path == root || !path.startsWith(root + QLatin1Char('/')) || !directory.cdUp())
            return root;
    }
}

QByteArray IndexManifest::toJson() const {
    QJsonObject files;
    for (auto it = this->files.cbegin(); it != this->files.cend(); ++it)
        files.insert(it.key(), QString::fromLatin1(it.value()));
    QJsonObject object{
        {QStringLiteral("version"), version},
        {QStringLiteral("indexer"), indexer},
        {QStringLiteral("indexerVersion"), indexerVersion},
        {QStringLiteral("language"), language},
        {QStringLiteral("commit"), commit},
        {QStringLiteral("project"), project},
        {QStringLiteral("started"), started.toUTC().toString(Qt::ISODate)},
        {QStringLiteral("finished"), finished.toUTC().toString(Qt::ISODate)},
        {QStringLiteral("files"), files},
    };
    return QJsonDocument(object).toJson(QJsonDocument::Indented);
}

std::optional<IndexManifest> IndexManifest::fromJson(const QByteArray& json) {
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    IndexManifest manifest;
    manifest.version = object.value(QStringLiteral("version")).toInt();
    if (manifest.version != 1)
        return std::nullopt;
    manifest.indexer = object.value(QStringLiteral("indexer")).toString();
    manifest.indexerVersion = object.value(QStringLiteral("indexerVersion")).toString();
    manifest.language = object.value(QStringLiteral("language")).toString();
    manifest.commit = object.value(QStringLiteral("commit")).toString();
    manifest.project = object.value(QStringLiteral("project")).toString();
    manifest.started =
        QDateTime::fromString(object.value(QStringLiteral("started")).toString(), Qt::ISODate);
    manifest.finished =
        QDateTime::fromString(object.value(QStringLiteral("finished")).toString(), Qt::ISODate);
    const QJsonObject files = object.value(QStringLiteral("files")).toObject();
    for (auto it = files.begin(); it != files.end(); ++it)
        manifest.files.insert(it.key(), it.value().toString().toLatin1());
    if (manifest.language.isEmpty() || !isHexCommit(manifest.commit))
        return std::nullopt;
    return manifest;
}

QString CodeIndexStore::defaultRoot() {
    if (qEnvironmentVariableIsSet("KETPLUS_CODE_INDEX_DIR"))
        return qEnvironmentVariable("KETPLUS_CODE_INDEX_DIR");
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation))
        .filePath(QStringLiteral("KetPlus/code-index"));
}

CodeIndexStore::CodeIndexStore(QString root) : root_(std::move(root)) {}

QString CodeIndexStore::repositoryId(const QString& commonDir) {
    return sha256Hex(QDir::cleanPath(commonDir).toUtf8(), 16);
}

QString CodeIndexStore::projectKey(const QString& project) {
    if (project.isEmpty())
        return QStringLiteral("root");
    QString name = QFileInfo(project).fileName();
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")), QStringLiteral("_"));
    return name.left(40) + QLatin1Char('-') + sha256Hex(project.toUtf8(), 10);
}

QString CodeIndexStore::directoryFor(const RepositoryState& repository, const QString& commit,
                                     const QString& project) const {
    return QDir(root_).filePath(repositoryId(repository.commonDir) + QLatin1Char('/') + commit +
                                QLatin1Char('/') + projectKey(project));
}

std::optional<IndexLocation> CodeIndexStore::find(const RepositoryState& repository,
                                                  const QString& project,
                                                  const QString& language) const {
    for (const QString& commit : repository.ancestors) {
        const QString directory = directoryFor(repository, commit, project);
        QFile file(QDir(directory).filePath(QStringLiteral("manifest.json")));
        if (!file.open(QIODevice::ReadOnly))
            continue;
        auto manifest = IndexManifest::fromJson(file.read(4 * 1024 * 1024));
        const QString indexPath = QDir(directory).filePath(language + QStringLiteral(".scip"));
        if (!manifest || manifest->language != language || !QFileInfo::exists(indexPath))
            continue;
        return IndexLocation{directory, indexPath, std::move(*manifest), commit == repository.head};
    }
    return std::nullopt;
}

std::optional<QByteArray> CodeIndexStore::indexedSource(const IndexLocation& location,
                                                        const RepositoryState& repository,
                                                        const QByteArray& blobId) const {
    if (blobId.size() != 40)
        return std::nullopt;
    QFile copy(QDir(location.directory)
                   .filePath(QStringLiteral("sources/") + QString::fromLatin1(blobId)));
    if (copy.open(QIODevice::ReadOnly)) {
        const QByteArray content = copy.readAll();
        if (gitBlobId(content) == blobId)
            return content;
    }
    const auto content =
        runGit(repository.worktreeRoot,
               {QStringLiteral("cat-file"), QStringLiteral("blob"), QString::fromLatin1(blobId)});
    if (content && gitBlobId(*content) == blobId)
        return content;
    return std::nullopt;
}

qint64 CodeIndexStore::sizeBytes() const { return directorySize(root_); }

void CodeIndexStore::prune(qint64 maxBytes, const QStringList& keepCommits) const {
    struct Entry final {
        QString path;
        QDateTime used;
        qint64 size{0};
    };
    std::vector<Entry> entries;
    qint64 total = 0;
    const QDir root(root_);
    for (const QString& repository : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QDir repositoryDir(root.filePath(repository));
        for (const QString& commit : repositoryDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString path = repositoryDir.filePath(commit);
            const qint64 size = directorySize(path);
            total += size;
            if (keepCommits.contains(commit))
                continue;
            entries.push_back({path, QFileInfo(path).lastModified(), size});
        }
    }
    std::sort(entries.begin(), entries.end(),
              [](const Entry& left, const Entry& right) { return left.used < right.used; });
    for (const Entry& entry : entries) {
        if (total <= maxBytes)
            break;
        if (QDir(entry.path).removeRecursively())
            total -= entry.size;
    }
}

} // namespace ketplus::codeintel
