#include "ToolLocations.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QVersionNumber>

#include <algorithm>

namespace faifocode::tool_locations {

QStringList commonToolDirectories() {
#if defined(Q_OS_WIN)
    QStringList directories;
    for (const char* variable : {"ProgramFiles", "ProgramFiles(x86)"}) {
        const QString base = qEnvironmentVariable(variable);
        if (base.isEmpty())
            continue;
        directories << QDir(base).filePath(QStringLiteral("Git/cmd"))
                    << QDir(base).filePath(QStringLiteral("nodejs"));
    }
    if (const QString appData = qEnvironmentVariable("APPDATA");
        !appData.isEmpty() && QDir::isAbsolutePath(appData))
        directories << QDir(appData).filePath(QStringLiteral("npm"));
    return directories;
#else
    return {QStringLiteral("/opt/homebrew/bin"), QStringLiteral("/usr/local/bin")};
#endif
}

namespace {

#if !defined(Q_OS_WIN)
struct NodeDirectories final {
    QStringList defaults;
    QStringList others;
};

QString existingDirectory(const QString& path) {
    return !path.isEmpty() && QFileInfo(path).isDir() ? QDir::cleanPath(path) : QString();
}

QString directoryFrom(const QProcessEnvironment& environment, const char* variable,
                      const QString& fallback) {
    const QString value = environment.value(QString::fromLatin1(variable));
    return QDir::isAbsolutePath(value) ? value : fallback;
}

// `v<version>` directories under `root`, newest first.
QStringList versionDirectories(const QString& root) {
    QList<std::pair<QVersionNumber, QString>> versions;
    for (const QString& name : QDir(root).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (!name.startsWith(QLatin1Char('v')))
            continue;
        const QVersionNumber version = QVersionNumber::fromString(name.mid(1));
        if (!version.isNull())
            versions.append({version, name});
    }
    std::sort(versions.begin(), versions.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    QStringList names;
    for (const auto& version : versions)
        names.append(version.second);
    return names;
}

// nvm's default alias names a version ("24", "v24.14.1"), "node" for the newest, or another
// alias such as "lts/*", which names the next one.
QString nvmDefaultVersion(const QDir& nvm, const QStringList& versions) {
    static const QRegularExpression aliasName(
        QStringLiteral("^[A-Za-z0-9._*-]+(/[A-Za-z0-9._*-]+)?$"));
    QString target = QStringLiteral("default");
    for (int depth = 0; depth < 5; ++depth) {
        QFile file(nvm.filePath(QStringLiteral("alias/") + target));
        if (!file.open(QIODevice::ReadOnly))
            break;
        const QString value = QString::fromUtf8(file.read(256)).trimmed();
        if (!aliasName.match(value).hasMatch() || value.contains(QStringLiteral("..")))
            return {};
        target = value;
    }
    if (versions.isEmpty() || target == QLatin1String("default"))
        return {};
    if (target == QLatin1String("node") || target == QLatin1String("stable"))
        return versions.first();
    const QString wanted = target.startsWith(QLatin1Char('v')) ? target.mid(1) : target;
    for (const QString& version : versions) {
        const QString number = version.mid(1);
        if (number == wanted || number.startsWith(wanted + QLatin1Char('.')))
            return version;
    }
    return {};
}

void addNvm(const QString& home, const QProcessEnvironment& environment,
            NodeDirectories& directories) {
    const QDir nvm(
        directoryFrom(environment, "NVM_DIR", QDir(home).filePath(QStringLiteral(".nvm"))));
    const QString root = nvm.filePath(QStringLiteral("versions/node"));
    const QStringList versions = versionDirectories(root);
    const QString chosen = nvmDefaultVersion(nvm, versions);
    for (const QString& version : versions) {
        const QString bin =
            existingDirectory(QDir(root).filePath(version + QStringLiteral("/bin")));
        if (bin.isEmpty())
            continue;
        if (version == chosen)
            directories.defaults.append(bin);
        else
            directories.others.append(bin);
    }
}

void addFnm(const QString& home, const QProcessEnvironment& environment,
            NodeDirectories& directories) {
    QStringList roots{QDir(home).filePath(QStringLiteral(".local/share/fnm")),
                      QDir(home).filePath(QStringLiteral("Library/Application Support/fnm")),
                      QDir(home).filePath(QStringLiteral(".fnm"))};
    if (const QString fromEnvironment = directoryFrom(environment, "FNM_DIR", {});
        !fromEnvironment.isEmpty())
        roots.prepend(fromEnvironment);
    for (const QString& root : roots) {
        if (!QFileInfo(root).isDir())
            continue;
        if (const QString bin =
                existingDirectory(QDir(root).filePath(QStringLiteral("aliases/default/bin")));
            !bin.isEmpty())
            directories.defaults.append(bin);
        const QString installed = QDir(root).filePath(QStringLiteral("node-versions"));
        for (const QString& version : versionDirectories(installed))
            if (const QString bin = existingDirectory(
                    QDir(installed).filePath(version + QStringLiteral("/installation/bin")));
                !bin.isEmpty())
                directories.others.append(bin);
        return;
    }
}

// npm's `prefix` from ~/.npmrc, where `npm install -g` puts its bin directory.
QString npmPrefix(const QString& home) {
    QFile file(QDir(home).filePath(QStringLiteral(".npmrc")));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    static const QRegularExpression prefix(QStringLiteral("^\\s*prefix\\s*=\\s*(.+?)\\s*$"));
    for (const QString& line : QString::fromUtf8(file.read(64 * 1024)).split(QLatin1Char('\n'))) {
        const auto match = prefix.match(line);
        if (!match.hasMatch())
            continue;
        QString value = match.captured(1);
        if (value.startsWith(QLatin1String("~/")))
            value = QDir(home).filePath(value.mid(2));
        value.replace(QLatin1String("${HOME}"), home);
        return QDir::isAbsolutePath(value) ? value : QString();
    }
    return {};
}

NodeDirectories nodeDirectories(const QString& home, const QProcessEnvironment& environment) {
    NodeDirectories directories;
    addNvm(home, environment, directories);
    addFnm(home, environment, directories);
    const QString prefix = npmPrefix(home);
    const QStringList bins{QDir(directoryFrom(environment, "VOLTA_HOME",
                                              QDir(home).filePath(QStringLiteral(".volta"))))
                               .filePath(QStringLiteral("bin")),
                           prefix.isEmpty() ? QString()
                                            : QDir(prefix).filePath(QStringLiteral("bin")),
                           QDir(home).filePath(QStringLiteral(".npm-global/bin"))};
    for (const QString& bin : bins)
        if (const QString existing = existingDirectory(bin);
            !existing.isEmpty() && !directories.defaults.contains(existing))
            directories.defaults.append(existing);
    return directories;
}
#endif

} // namespace

QStringList nodeToolDirectories(const QString& home, const QProcessEnvironment& environment) {
#if defined(Q_OS_WIN)
    Q_UNUSED(home);
    Q_UNUSED(environment);
    return {};
#else
    const NodeDirectories directories = nodeDirectories(home, environment);
    return directories.defaults + directories.others;
#endif
}

QString pathWithToolDirectories(const QString& path, const QString& home,
                                const QProcessEnvironment& environment) {
#if defined(Q_OS_WIN)
    Q_UNUSED(home);
    Q_UNUSED(environment);
    return path;
#else
    const NodeDirectories node = nodeDirectories(home, environment);
    QStringList entries = path.split(QLatin1Char(':'), Qt::SkipEmptyParts);
    QStringList present;
    for (const QString& entry : entries)
        present.append(QDir::cleanPath(entry));
    const QStringList wanted = node.defaults +
                               QStringList{QDir(home).filePath(QStringLiteral(".local/bin"))} +
                               commonToolDirectories() + node.others;
    for (const QString& directory : wanted) {
        const QString clean = QDir::cleanPath(directory);
        if (present.contains(clean) || !QFileInfo(clean).isDir())
            continue;
        entries.append(clean);
        present.append(clean);
    }
    return entries.join(QLatin1Char(':'));
#endif
}

void addToolDirectoriesToPath() {
#if !defined(Q_OS_WIN)
    const QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    const QString path = environment.value(QStringLiteral("PATH"));
    const QString extended = pathWithToolDirectories(path, QDir::homePath(), environment);
    if (extended != path)
        qputenv("PATH", extended.toLocal8Bit());
#endif
}

QString findTool(const QString& name) {
    const QString onPath = QStandardPaths::findExecutable(name);
    return onPath.isEmpty() ? QStandardPaths::findExecutable(name, commonToolDirectories())
                            : onPath;
}

bool isScriptWrapper(const QString& path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QLatin1String("cmd") || suffix == QLatin1String("bat") ||
           suffix == QLatin1String("ps1");
}

namespace {

QString binScript(const QDir& packageDirectory, const QString& binName) {
    QFile file(packageDirectory.filePath(QStringLiteral("package.json")));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QJsonValue bin =
        QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("bin"));
    const QString relative =
        bin.isString() ? bin.toString() : bin.toObject().value(binName).toString();
    if (relative.isEmpty())
        return {};
    const QString script = QDir::cleanPath(packageDirectory.filePath(relative));
    const QString root = QDir::cleanPath(packageDirectory.absolutePath()) + QLatin1Char('/');
    return script.startsWith(root) && QFileInfo(script).isFile() ? script : QString();
}

} // namespace

std::optional<Command> npmCliCommand(const QString& executable, const QString& package,
                                     const QString& binName) {
    const QFileInfo shim(executable);
    if (!isScriptWrapper(executable))
        return Command{executable, {}};
    const QDir directory = shim.absoluteDir();
    const QString script =
        binScript(QDir(directory.filePath(QStringLiteral("node_modules/") + package)), binName);
    if (script.isEmpty())
        return std::nullopt;
    // nvm for Windows and the Node installer keep node.exe beside the global bin directory
    // or in `nodejs`; the PATH comes last.
    QString node = directory.filePath(QStringLiteral("node.exe"));
    if (!QFileInfo::exists(node))
        node = findTool(QStringLiteral("node"));
    // PATHEXT can make `node` resolve to node.cmd; that is a wrapper, not the runtime.
    if (node.isEmpty() || isScriptWrapper(node))
        return std::nullopt;
    return Command{node, {QDir::toNativeSeparators(script)}};
}

} // namespace faifocode::tool_locations
