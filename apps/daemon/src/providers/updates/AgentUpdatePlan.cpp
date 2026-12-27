#include "providers/updates/AgentUpdatePlan.h"

#include "FaifoCodeProductVersion.h"
#include "core/PathLinks.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>

namespace faifocode::daemon::agent_updates {
namespace {

QJsonObject readJson(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

QMutex& rootMutex() {
    static QMutex mutex;
    return mutex;
}

QString& rootStorage() {
    static QString root;
    return root;
}

const QString sdkPackage =
    QStringLiteral("node_modules/@anthropic-ai/claude-agent-sdk/package.json");

bool isCopyName(const QString& name) {
    static const QRegularExpression safe(QStringLiteral("^\\d+(?:\\.\\d+)+(?:-[0-9A-Za-z.-]+)?$"));
    return safe.match(name).hasMatch();
}

// The version a folder of the root is named after, a staging folder's included.
QString copyVersion(const QString& name) {
    return name.endsWith(sidecarStagingSuffix) ? name.chopped(sidecarStagingSuffix.size()) : name;
}

const QString sidecarName = QStringLiteral("faifocode-claude-sidecar");

// Whether the updater made this folder of the root. The name alone does not say: a person may keep
// `1.2.0-backup` there, and a copy they made of one has the version it was copied from inside.
bool isUpdatersFolder(const QString& path, const QString& version) {
    if (!isCopyName(version) || path_links::isLink(path))
        return false;
    const QJsonObject runtime = readJson(QDir(path).filePath(QStringLiteral("runtime.json")));
    return runtime.value(QStringLiteral("name")).toString() == sidecarName &&
           runtime.value(QStringLiteral("sdkVersion")).toString() == version;
}

// The version `root/current` names, empty when it cannot be read or names none.
QString currentCopy(const QString& root) {
    QFile current(QDir(root).filePath(QStringLiteral("current")));
    if (!current.open(QIODevice::ReadOnly))
        return {};
    const QString version = QString::fromUtf8(current.readLine(64)).trimmed();
    return isCopyName(version) ? version : QString();
}

} // namespace

bool compiledIn() { return FAIFOCODE_AGENT_UPDATES_ENABLED != 0; }

bool enabled(const QProcessEnvironment& environment) {
    const QString disabled = environment.value(QStringLiteral("FAIFOCODE_DISABLE_AGENT_UPDATES"));
    return compiledIn() && (disabled.isEmpty() || disabled == QStringLiteral("0"));
}

InstallMethod installMethod(const QString& canonicalExecutable, const QString& package) {
#if defined(Q_OS_WIN)
    Q_UNUSED(canonicalExecutable)
    Q_UNUSED(package)
    return {};
#else
    const QString path = QDir::fromNativeSeparators(canonicalExecutable);
    InstallMethod method;
    if (path.isEmpty())
        return method;
    const QString npmMarker = QStringLiteral("/lib/node_modules/%1/").arg(package);
    if (const qsizetype at = path.indexOf(npmMarker); !package.isEmpty() && at > 0) {
        method.kind = InstallMethod::Kind::NpmGlobal;
        method.prefix = path.left(at);
        return method;
    }
    static const QRegularExpression formula(QStringLiteral("^(.+)/Cellar/([^/]+)/[^/]+/"));
    static const QRegularExpression cask(QStringLiteral("^(.+)/Caskroom/([^/]+)/[^/]+/"));
    for (const auto& [expression, kind] :
         {std::pair{&formula, InstallMethod::Kind::HomebrewFormula},
          std::pair{&cask, InstallMethod::Kind::HomebrewCask}}) {
        if (const auto match = expression->match(path); match.hasMatch()) {
            method.kind = kind;
            method.prefix = match.captured(1);
            method.name = match.captured(2);
            return method;
        }
    }
    return method;
#endif
}

QString npmGlobalVersion(const QString& prefix, const QString& package) {
    return readJson(QDir(prefix).filePath(
                        QStringLiteral("lib/node_modules/%1/package.json").arg(package)))
        .value(QStringLiteral("version"))
        .toString();
}

int compareVersions(const QString& left, const QString& right) {
    const auto split = [](const QString& version) {
        const qsizetype end = version.indexOf(QRegularExpression(QStringLiteral("[-+]")));
        return std::pair{version.left(end < 0 ? version.size() : end),
                         end < 0 || version.at(end) == QLatin1Char('+') ? QString()
                                                                        : version.mid(end + 1)};
    };
    const auto [leftCore, leftPre] = split(left.trimmed());
    const auto [rightCore, rightPre] = split(right.trimmed());
    const QStringList leftParts = leftCore.split(QLatin1Char('.'));
    const QStringList rightParts = rightCore.split(QLatin1Char('.'));
    for (qsizetype i = 0; i < std::max(leftParts.size(), rightParts.size()); ++i) {
        const qlonglong a = i < leftParts.size() ? leftParts.at(i).toLongLong() : 0;
        const qlonglong b = i < rightParts.size() ? rightParts.at(i).toLongLong() : 0;
        if (a != b)
            return a < b ? -1 : 1;
    }
    if (leftPre == rightPre)
        return 0;
    if (leftPre.isEmpty())
        return 1;
    if (rightPre.isEmpty())
        return -1;
    return leftPre < rightPre ? -1 : 1;
}

QString parsedVersion(const QString& output) {
    static const QRegularExpression version(
        QStringLiteral("^\\s*['\"]?v?(\\d+(?:\\.\\d+)+(?:-[0-9A-Za-z.-]+)?)['\"]?\\s*$"));
    for (const QString& line : output.split(QLatin1Char('\n'))) {
        if (const auto match = version.match(line); match.hasMatch())
            return match.captured(1);
    }
    return {};
}

void setUpdatedSidecarRoot(const QString& root) {
    const QMutexLocker lock(&rootMutex());
    rootStorage() = root;
}

QString updatedSidecarRoot() {
    const QMutexLocker lock(&rootMutex());
    return rootStorage();
}

QString updatedSidecarEntry(const QString& bundledEntry) {
    const QString root = updatedSidecarRoot();
    if (root.isEmpty() || bundledEntry.isEmpty())
        return {};
    const QString version = currentCopy(root);
    if (version.isEmpty())
        return {};
    const QDir updated(QDir(root).filePath(version));
    const QString entry = updated.filePath(QStringLiteral("index.mjs"));
    if (!QFileInfo(entry).isFile() || !QFileInfo::exists(updated.filePath(sdkPackage)))
        return {};
    const QString bundledDirectory = QFileInfo(bundledEntry).absolutePath();
    // A package that leaves the SDK out runs the user's install, never a downloaded copy.
    if (sidecarSdkVersion(bundledDirectory).isEmpty())
        return {};
    const QJsonObject runtime = readJson(updated.filePath(QStringLiteral("runtime.json")));
    if (runtime.value(QStringLiteral("source")).toString() != sidecarSource(bundledDirectory))
        return {};
    if (compareVersions(runtime.value(QStringLiteral("sdkVersion")).toString(),
                        sidecarSdkVersion(bundledDirectory)) <= 0)
        return {};
    return QFileInfo(entry).canonicalFilePath();
}

QStringList unneededSidecarCopies(const QString& root, const QString& runningEntry) {
    const QString current = currentCopy(root);
    if (current.isEmpty() ||
        (!runningEntry.isEmpty() && path_links::resolvedPath(runningEntry).isEmpty()))
        return {};
    const QDir folder(root);
    QStringList copies;
    QStringList unneeded;
    for (const QString& name :
         folder.entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name)) {
        if (isUpdatersFolder(folder.filePath(name), copyVersion(name)))
            (name.endsWith(sidecarStagingSuffix) ? unneeded : copies).append(name);
    }
    if (!copies.contains(current))
        return {};
    QString previous;
    for (const QString& name : std::as_const(copies)) {
        if (compareVersions(name, current) < 0 &&
            (previous.isEmpty() || compareVersions(name, previous) > 0))
            previous = name;
    }
    for (const QString& name : std::as_const(copies)) {
        if (!previous.isEmpty() && compareVersions(name, previous) < 0)
            unneeded.append(name);
    }
    unneeded.removeIf([&](const QString& name) {
        return !runningEntry.isEmpty() &&
               path_links::resolvesInside(runningEntry, folder.filePath(name));
    });
    return unneeded;
}

bool removeSidecarCopy(const QString& root, const QString& name) {
    const QString path = QDir(root).filePath(name);
    const QString version = copyVersion(name);
    // The first step reaches through `path`, so a link there would lead it out of the root. It also
    // takes seconds, so the folder is looked at again before the second.
    return isUpdatersFolder(path, version) &&
           path_links::removeRecursively(QDir(path).filePath(QStringLiteral("node_modules"))) &&
           isUpdatersFolder(path, version) && path_links::removeRecursively(path);
}

QJsonObject stagingSidecarRuntime(const QString& version) {
    return {{QStringLiteral("name"), sidecarName}, {QStringLiteral("sdkVersion"), version}};
}

QStringList sidecarSourceFiles(const QString& bundledDirectory) {
    QStringList files =
        QDir(bundledDirectory).entryList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
    files.removeAll(QStringLiteral("runtime.json"));
    return files;
}

QString sidecarSource(const QString& bundledDirectory) {
    const QStringList files = sidecarSourceFiles(bundledDirectory);
    if (files.isEmpty())
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const QString& name : files) {
        QFile file(QDir(bundledDirectory).filePath(name));
        if (!file.open(QIODevice::ReadOnly))
            return {};
        const QByteArray content = file.readAll();
        hash.addData(name.toUtf8());
        hash.addData(QByteArrayView("\0", 1));
        hash.addData(QByteArray::number(content.size()));
        hash.addData(QByteArrayView("\0", 1));
        hash.addData(content);
    }
    return QString::fromLatin1(hash.result().toHex());
}

QString sidecarSdkVersion(const QString& directory) {
    const QDir dir(directory);
    const QString staged = readJson(dir.filePath(QStringLiteral("runtime.json")))
                               .value(QStringLiteral("sdkVersion"))
                               .toString();
    return staged.isEmpty()
               ? readJson(dir.filePath(sdkPackage)).value(QStringLiteral("version")).toString()
               : staged;
}

QJsonObject updatedSidecarRuntime(const QString& directory, const QString& source) {
    const QDir dir(directory);
    const QJsonObject package = readJson(dir.filePath(QStringLiteral("package.json")));
    const QJsonObject sdk = readJson(dir.filePath(sdkPackage));
    return {{QStringLiteral("name"), sidecarName},
            {QStringLiteral("version"),
             package.value(QStringLiteral("version")).toString(QStringLiteral("0.1.0"))},
            {QStringLiteral("sdk"), sdk.value(QStringLiteral("name"))},
            {QStringLiteral("sdkVersion"), sdk.value(QStringLiteral("version"))},
            {QStringLiteral("claudeCodeVersion"), sdk.value(QStringLiteral("claudeCodeVersion"))},
            {QStringLiteral("entry"), QStringLiteral("index.mjs")},
            {QStringLiteral("source"), source}};
}

} // namespace faifocode::daemon::agent_updates
