#include "providers/claude/ClaudePairFolder.h"

#include "providers/compat/ProviderCompatibility.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QSysInfo>

#include <algorithm>

namespace faifocode::daemon::claude {
namespace {

const QString sdkPackage = QStringLiteral("node_modules/@anthropic-ai/claude-agent-sdk");

QByteArray fileDigest(const QString& path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
        return {};
    return hash.result().toHex();
}

QString native(const QString& path) { return QDir::toNativeSeparators(path); }

// For PowerShell, cmd or a POSIX shell. PowerShell expands `$` and backticks inside double
// quotes, which cmd does not take as quoting a path with them either.
QString quoted(const QString& path, const bool windows) {
    if (!windows)
        return QLatin1Char('\'') +
               QString(path).replace(QStringLiteral("'"), QStringLiteral("'\\''")) +
               QLatin1Char('\'');
    const QString shown = QString(path).replace(QLatin1Char('/'), QLatin1Char('\\'));
    if (shown.contains(QLatin1Char('$')) || shown.contains(QLatin1Char('`')))
        return QLatin1Char('\'') +
               QString(shown).replace(QStringLiteral("'"), QStringLiteral("''")) +
               QLatin1Char('\'');
    return QLatin1Char('"') + shown + QLatin1Char('"');
}

struct Problem final {
    State state{State::Ready};
    QString detail;
};

Problem checkPair(const Pair& pair, const QString& folder, const QString& platform,
                  DigestCache& digests) {
    const QDir sdk(QDir(folder).filePath(sdkPackage));
    const QString manifest = sdk.filePath(QStringLiteral("package.json"));
    QFile file(manifest);
    if (!file.open(QIODevice::ReadOnly))
        return {State::Incomplete, native(manifest) + QStringLiteral(" is missing")};
    const QString version = QJsonDocument::fromJson(file.readAll())
                                .object()
                                .value(QStringLiteral("version"))
                                .toString();
    if (version.isEmpty())
        return {State::Incomplete, native(manifest) + QStringLiteral(" is damaged")};
    if (version != pair.sdk)
        return {State::Mismatch, QStringLiteral("%1 has version %2 where %3 belongs")
                                     .arg(native(manifest), version, pair.sdk)};
    const Program expected = pair.programs.value(platform);
    const QFileInfo program(programPath(folder, platform));
    if (!program.isFile())
        return {State::Incomplete, native(program.filePath()) + QStringLiteral(" is missing")};
    if (program.size() < expected.size)
        return {State::Incomplete, native(program.filePath()) + QStringLiteral(" is cut short")};
    if (treeDigest(sdk.path()) != pair.sdkTree)
        return {
            State::Mismatch,
            QStringLiteral("the files in %1 differ from the tested ones").arg(native(sdk.path()))};
    if (program.size() != expected.size || digests.digest(program.filePath()) != expected.sha256)
        return {State::Mismatch,
                native(program.filePath()) + QStringLiteral(" differs from the tested file")};
    return {};
}

} // namespace

QString stateName(const State state) {
    switch (state) {
    case State::Ready:
        return QStringLiteral("ready");
    case State::ReadyOlder:
        return QStringLiteral("ready_older");
    case State::Incomplete:
        return QStringLiteral("incomplete");
    case State::Outdated:
        return QStringLiteral("outdated");
    case State::Mismatch:
        return QStringLiteral("mismatch");
    case State::Missing:
    case State::Unsupported:
        break;
    }
    return QStringLiteral("missing");
}

Install Inspection::at(const QString& installFolder) const {
    for (const Install& install : usable)
        if (install.folder == installFolder)
            return install;
    return {};
}

QByteArray DigestCache::digest(const QString& path) {
    const QMutexLocker lock(&mutex_);
    const QFileInfo info(path);
    const qint64 size = info.size();
    const QDateTime modified = info.lastModified();
    const Entry known = entries_.value(path);
    if (!known.sha256.isEmpty() && known.size == size && known.modified == modified)
        return known.sha256;
    ++reads_;
    const QByteArray sha256 = fileDigest(path);
    entries_.insert(path, {size, modified, sha256});
    return sha256;
}

int DigestCache::reads() const {
    const QMutexLocker lock(&mutex_);
    return reads_;
}

QString hostPlatform() {
    const QString processor = QSysInfo::buildCpuArchitecture();
    const QString cpu = processor == QStringLiteral("x86_64") ? QStringLiteral("x64") : processor;
#if defined(Q_OS_WIN)
    return QStringLiteral("win32-") + cpu;
#elif defined(Q_OS_MACOS)
    return QStringLiteral("darwin-") + cpu;
#elif defined(__GLIBC__)
    // npm before 10.4.0 installs the glibc and the musl package: the C library picks one.
    return QStringLiteral("linux-") + cpu;
#else
    return QStringLiteral("linux-") + cpu + QStringLiteral("-musl");
#endif
}

QString installRoot(const QString& home) {
    return QDir(home).filePath(QStringLiteral(".faifocode/claude"));
}

QByteArray treeDigest(const QString& directory) {
    const QDir root(directory);
    if (!root.exists() || QFileInfo(directory).isSymLink())
        return {};
    QList<QByteArray> paths;
    QDirIterator it(directory,
                    QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const QFileInfo info = it.fileInfo();
        if (info.isSymLink())
            return {};
        if (!info.isDir())
            paths.append(root.relativeFilePath(info.filePath()).toUtf8());
    }
    std::sort(paths.begin(), paths.end());
    QCryptographicHash tree(QCryptographicHash::Sha256);
    for (const QByteArray& path : std::as_const(paths)) {
        const QString full = root.filePath(QString::fromUtf8(path));
        const QByteArray digest = fileDigest(full);
        if (digest.isEmpty())
            return {};
        tree.addData(path + '\0' + QByteArray::number(QFileInfo(full).size()) + '\0' + digest +
                     '\n');
    }
    return tree.result().toHex();
}

QString programPath(const QString& folder, const QString& platform) {
    return QDir(folder).filePath(QStringLiteral("node_modules/@anthropic-ai/claude-agent-sdk-%1/%2")
                                     .arg(platform, platform.startsWith(QStringLiteral("win32"))
                                                        ? QStringLiteral("claude.exe")
                                                        : QStringLiteral("claude")));
}

Inspection inspect(const PairList& list, const QString& home, const QString& platform,
                   DigestCache& digests) {
    Inspection result;
    if (list.isEmpty()) {
        result.state = State::Unsupported;
        return result;
    }
    const QDir root(installRoot(home));
    result.folder = root.filePath(list.current().sdk);
    result.sdk = list.current().sdk;
    result.claudeCode = list.current().claudeCode;
    if (!list.current().programs.contains(platform)) {
        result.state = State::Unsupported;
        return result;
    }
    Problem first;
    QStringList listed;
    for (const Pair& pair : list.pairs) {
        listed.append(pair.sdk);
        const QString folder = root.filePath(pair.sdk);
        if (!pair.programs.contains(platform) || !QFileInfo::exists(folder))
            continue;
        const Problem problem = checkPair(pair, folder, platform, digests);
        if (problem.state == State::Ready) {
            result.usable.append(
                {folder, programPath(folder, platform), pair.sdk, pair.claudeCode});
        } else if (folder == result.folder) {
            // A damaged older pair is not worth repairing: the current one is asked for instead.
            first = problem;
            result.broken = true;
        }
    }
    bool older = false;
    const compat::Version oldest = compat::parseVersion(list.pairs.last().sdk);
    const QStringList folders = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString& name : folders) {
        if (listed.contains(name))
            continue;
        const compat::Version version = compat::parseVersion(name);
        if (!version.isValid())
            continue;
        result.unusedFolders.append(root.filePath(name));
        older = older || compat::compare(version, oldest) < 0;
    }
    result.detail = first.detail;
    if (!result.usable.isEmpty())
        result.state = result.selected().sdk == result.sdk ? State::Ready : State::ReadyOlder;
    else if (first.state != State::Ready)
        result.state = first.state;
    else
        result.state = older ? State::Outdated : State::Missing;
    return result;
}

QString installCommand(const QString& folder, const QString& sdk, const bool windows) {
    return QStringLiteral("%1 install --prefix %2 --save-exact --ignore-scripts --omit=peer "
                          "--legacy-peer-deps @anthropic-ai/claude-agent-sdk@%3")
        .arg(windows ? QStringLiteral("npm.cmd") : QStringLiteral("npm"), quoted(folder, windows),
             sdk);
}

QString repairCommand(const QString& folder, const QString& sdk, const bool windows) {
    // Removed, then installed: a second `install` keeps a missing platform package as it is, and
    // `ci` needs a lockfile that an interrupted install never wrote. One line, joined by `;`,
    // because Type in Terminal drops line breaks; PowerShell 5.1 has no `&&`.
    const QString removal =
        QStringLiteral("%1 uninstall --prefix %2 --ignore-scripts --omit=peer --legacy-peer-deps "
                       "@anthropic-ai/claude-agent-sdk")
            .arg(windows ? QStringLiteral("npm.cmd") : QStringLiteral("npm"),
                 quoted(folder, windows));
    return removal + QStringLiteral("; ") + installCommand(folder, sdk, windows);
}

QString loginCommand(const QString& program, const bool windows) {
    if (!windows)
        return quoted(program, false) + QStringLiteral(" auth login");
    // PowerShell runs a quoted path only with `&`, and single quotes keep it as it is.
    return QStringLiteral("& '%1' auth login")
        .arg(QString(program)
                 .replace(QLatin1Char('/'), QLatin1Char('\\'))
                 .replace(QStringLiteral("'"), QStringLiteral("''")));
}

} // namespace faifocode::daemon::claude
