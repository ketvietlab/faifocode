#include "providers/downloads/ToolList.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSysInfo>
#include <QUrl>

namespace faifocode::daemon::downloads {
namespace {

bool isDigest(const QByteArray& value, const int bytes) {
    static const QRegularExpression hex(QStringLiteral("^[0-9a-f]+$"));
    return value.size() == bytes * 2 && hex.match(QString::fromLatin1(value)).hasMatch();
}

bool isRelativePath(const QString& path) {
    return !path.isEmpty() && QDir::isRelativePath(path) && QDir::cleanPath(path) == path &&
           path != QStringLiteral("..") && !path.startsWith(QStringLiteral("../"));
}

// A version names a directory, so it holds nothing a path could be built from.
bool isVersion(const QString& version) {
    static const QRegularExpression pattern(QStringLiteral("^[0-9A-Za-z][0-9A-Za-z.+-]{0,63}$"));
    return pattern.match(version).hasMatch();
}

QByteArray digest(const QJsonObject& object, const char* key) {
    return object.value(QLatin1String(key)).toString().toLatin1().toLower();
}

bool parsePackage(const QJsonObject& object, const QString& version, const bool allowHttp,
                  Package* package, QString* error) {
    package->version = object.value(QStringLiteral("version")).toString(version);
    package->url = object.value(QStringLiteral("url")).toString();
    package->size = object.value(QStringLiteral("size")).toInteger();
    package->unpackedSize = object.value(QStringLiteral("unpacked_size")).toInteger();
    package->sha512 = digest(object, "sha512");
    package->treeSha256 = digest(object, "tree_sha256");
    package->executable = object.value(QStringLiteral("executable")).toString();
    package->executableSha256 = digest(object, "executable_sha256");
    for (const auto& signer : object.value(QStringLiteral("signers")).toArray())
        package->signers.append(signer.toString());
    for (const auto& value : object.value(QStringLiteral("pinned_files")).toArray()) {
        const QJsonObject file = value.toObject();
        PinnedFile pinned{file.value(QStringLiteral("path")).toString(), digest(file, "sha256")};
        if (!isRelativePath(pinned.path) || !isDigest(pinned.sha256, 32)) {
            *error = QStringLiteral("a pinned file is incomplete");
            return false;
        }
        package->pinnedFiles.append(pinned);
    }
    const QUrl url(package->url);
    const bool scheme = url.scheme() == QStringLiteral("https") ||
                        (allowHttp && url.scheme() == QStringLiteral("http"));
    if (object.value(QStringLiteral("format")).toString() != QStringLiteral("tar.gz") ||
        !url.isValid() || !scheme || url.host().isEmpty())
        *error = QStringLiteral("a package needs an HTTPS tar.gz URL");
    else if (!isVersion(package->version) || package->size <= 0 || package->unpackedSize <= 0 ||
             !isDigest(package->sha512, 64))
        *error = QStringLiteral("a package needs a version, sizes and a SHA-512");
    else if (!package->treeSha256.isEmpty() && !isDigest(package->treeSha256, 32))
        *error = QStringLiteral("tree_sha256 is not a SHA-256");
    else if (!package->executable.isEmpty() &&
             (!isRelativePath(package->executable) || !isDigest(package->executableSha256, 32)))
        *error = QStringLiteral("an executable needs a relative path and a SHA-256");
    else
        return true;
    return false;
}

bool parseRelease(const QString& agent, const QJsonObject& object, const bool allowHttp,
                  Release* release, QString* error) {
    release->version = object.value(QStringLiteral("version")).toString();
    if (!isVersion(release->version)) {
        *error = QStringLiteral("a release needs a version");
        return false;
    }
    const bool pair = agent == QStringLiteral("claude");
    if (pair) {
        Package sdk;
        if (!parsePackage(object.value(QStringLiteral("sdk")).toObject(), release->version,
                          allowHttp, &sdk, error))
            return false;
        if (sdk.treeSha256.isEmpty()) {
            *error = QStringLiteral("Claude's SDK needs tree_sha256");
            return false;
        }
        release->sdk = sdk;
    }
    const QJsonObject platforms = object.value(QStringLiteral("platforms")).toObject();
    for (auto it = platforms.begin(); it != platforms.end(); ++it) {
        Package package;
        // The executable's package of a pair is published under the SDK's version.
        if (!parsePackage(it.value().toObject(), pair ? release->sdk->version : release->version,
                          allowHttp, &package, error))
            return false;
        if (package.executable.isEmpty() || (pair && package.treeSha256.isEmpty())) {
            *error = QStringLiteral("a platform entry needs its executable and digests");
            return false;
        }
        release->platforms.insert(it.key(), package);
    }
    return true;
}

} // namespace

Host Host::current() {
    Host host;
#if defined(Q_OS_WIN)
    host.system = QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    host.system = QStringLiteral("macos");
#else
    host.system = QStringLiteral("linux");
#endif
    const QString arch = QSysInfo::buildCpuArchitecture();
    host.arch = arch == QStringLiteral("x86_64") ? QStringLiteral("x64") : arch;
    return host;
}

bool parseToolList(const QByteArray& json, ToolList* list, QString* error, const bool allowHttp) {
    QJsonParseError parse;
    const QJsonObject root = QJsonDocument::fromJson(json, &parse).object();
    if (parse.error != QJsonParseError::NoError ||
        root.value(QStringLiteral("manifest_version")).toInt() != 1) {
        *error = QStringLiteral("not a version 1 agent tool list");
        return false;
    }
    ToolList parsed;
    const QJsonObject agents = root.value(QStringLiteral("agents")).toObject();
    for (auto it = agents.begin(); it != agents.end(); ++it) {
        static const QStringList known{QStringLiteral("claude"), QStringLiteral("codex"),
                                       QStringLiteral("cursor"), QStringLiteral("copilot"),
                                       QStringLiteral("antigravity")};
        if (!known.contains(it.key())) {
            *error = QStringLiteral("unknown agent");
            return false;
        }
        const QJsonObject object = it.value().toObject();
        AgentEntry entry;
        entry.vendor = object.value(QStringLiteral("vendor")).toString();
        entry.termsUrl = object.value(QStringLiteral("terms_url")).toString();
        if (entry.vendor.isEmpty() || !entry.termsUrl.startsWith(QStringLiteral("https://"))) {
            *error = QStringLiteral("%1: vendor and terms_url are required").arg(it.key());
            return false;
        }
        for (const auto& system : object.value(QStringLiteral("enabled_on")).toArray())
            entry.enabledOn.append(system.toString());
        if (!parseRelease(it.key(), object, allowHttp, &entry.current, error))
            return false;
        for (const auto& value : object.value(QStringLiteral("also_supported")).toArray()) {
            Release release;
            if (!parseRelease(it.key(), value.toObject(), allowHttp, &release, error))
                return false;
            entry.alsoSupported.append(release);
        }
        parsed.agents.insert(it.key(), entry);
    }
    *list = parsed;
    return true;
}

ToolList builtInToolList() {
    ToolList list;
    QFile file(QStringLiteral(":/faifocode/daemon/agent-tools.json"));
    QString error;
    if (!file.open(QIODevice::ReadOnly) || !parseToolList(file.readAll(), &list, &error))
        qWarning("agent tools: the built-in list is unusable: %s", qPrintable(error));
    return list;
}

bool downloadEnabled(const ToolList& list, const QString& agent, const Host& host,
                     const QString& override, const bool developmentBuild) {
    const auto entry = list.agents.constFind(agent);
    if (entry == list.agents.cend() || !entry->current.platforms.contains(host.platform()))
        return false;
    if (developmentBuild) {
        for (const QString& name : override.split(u',', Qt::SkipEmptyParts)) {
            if (name.trimmed() == agent)
                return true;
        }
    }
    return entry->enabledOn.contains(host.system);
}

} // namespace faifocode::daemon::downloads
