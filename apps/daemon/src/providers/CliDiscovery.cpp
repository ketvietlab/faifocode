#include "providers/CliDiscovery.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>

namespace faifocode::daemon::cli_discovery {
QString normalizedPath(QString path, Platform platform) {
    if (platform == Platform::Windows)
        path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const bool unc = platform == Platform::Windows && path.startsWith(QStringLiteral("//"));
    path = QDir::cleanPath(path);
    // Keep Windows UNC semantics when the resolver is tested on a Unix host.
    if (unc && !path.startsWith(QStringLiteral("//")))
        path.prepend(QLatin1Char('/'));
    return path;
}

bool isAbsolute(const QString& path, Platform platform) {
    if (platform != Platform::Windows)
        return path.startsWith(QLatin1Char('/'));
    return path.startsWith(QStringLiteral("//")) ||
           (path.size() >= 3 && path.at(0).isLetter() && path.at(1) == QLatin1Char(':') &&
            path.at(2) == QLatin1Char('/'));
}

QString environmentValue(const DiscoveryContext& context, const QString& key) {
    if (context.platform == Platform::Windows) {
        for (const auto& candidate : context.environment.keys())
            if (candidate.compare(key, Qt::CaseInsensitive) == 0)
                return context.environment.value(candidate);
    }
    return context.environment.value(key);
}

QString joinedPath(const QString& directory, const QString& name, Platform platform) {
    if (directory.isEmpty())
        return {};
    return normalizedPath(directory + QLatin1Char('/') + name, platform);
}

bool isRunnable(const DiscoveryContext& context, const QString& path) {
    return isAbsolute(path, context.platform) && context.isRunnableFile &&
           context.isRunnableFile(path);
}

namespace {

QStringList pathNames(const DiscoveryContext& context, const QString& name) {
    if (context.platform != Platform::Windows)
        return {name};
    const QStringList supported{QStringLiteral(".exe"), QStringLiteral(".com"),
                                QStringLiteral(".bat"), QStringLiteral(".cmd"),
                                QStringLiteral(".ps1")};
    QStringList extensions;
    for (const auto& extension : environmentValue(context, QStringLiteral("PATHEXT"))
                                     .toLower()
                                     .split(QLatin1Char(';'), Qt::SkipEmptyParts))
        if (supported.contains(extension) && !extensions.contains(extension))
            extensions.append(extension);
    // Include supported script wrappers even when a GUI process has no PATHEXT.
    for (const auto& extension : supported)
        if (!extensions.contains(extension))
            extensions.append(extension);
    QStringList names;
    for (const auto& extension : extensions)
        names.append(name + extension);
    return names;
}

} // namespace

DiscoveryContext systemDiscoveryContext() {
#if defined(Q_OS_WIN)
    constexpr auto platform = Platform::Windows;
#elif defined(Q_OS_MACOS)
    constexpr auto platform = Platform::MacOS;
#else
    constexpr auto platform = Platform::Linux;
#endif
    return {platform, QProcessEnvironment::systemEnvironment(), QDir::homePath(),
            [](const QString& path) {
                const QFileInfo file(path);
                if (!file.isFile())
                    return false;
#if defined(Q_OS_WIN)
                return QStringList{QStringLiteral("exe"), QStringLiteral("com"),
                                   QStringLiteral("cmd"), QStringLiteral("bat"),
                                   QStringLiteral("ps1")}
                    .contains(file.suffix().toLower());
#else
                return file.isExecutable();
#endif
            }};
}

QString findOnPath(const DiscoveryContext& context, const QString& name,
                   const QStringList& wellKnown) {
    QSet<QString> visited;
    const auto probe = [&](const QString& path) {
        const QString key = context.platform == Platform::Windows ? path.toLower() : path;
        if (visited.contains(key))
            return false;
        visited.insert(key);
        return isRunnable(context, path);
    };
    const QChar separator =
        context.platform == Platform::Windows ? QLatin1Char(';') : QLatin1Char(':');
    for (QString directory : environmentValue(context, QStringLiteral("PATH")).split(separator)) {
        if (context.platform == Platform::Windows && directory.startsWith(QLatin1Char('"')) &&
            directory.endsWith(QLatin1Char('"')))
            directory = directory.mid(1, directory.size() - 2);
        if (directory.isEmpty())
            continue;
        directory = normalizedPath(directory, context.platform);
        // Never implicitly execute a repository-local CLI via '.' or a relative PATH entry.
        if (!isAbsolute(directory, context.platform))
            continue;
        for (const auto& name : pathNames(context, name)) {
            const QString path = joinedPath(directory, name, context.platform);
            if (probe(path))
                return path;
        }
    }
    for (const auto& path : wellKnown)
        if (probe(path))
            return path;
    return {};
}

} // namespace faifocode::daemon::cli_discovery
