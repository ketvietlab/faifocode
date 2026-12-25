#pragma once

#include <QProcessEnvironment>
#include <QStringList>

#include <functional>

// How an external agent CLI is found on each system, shared by the providers that start one.
namespace faifocode::daemon::cli_discovery {

enum class Platform { MacOS, Linux, Windows };

// Discovery has no implicit dependency on the process environment, cwd or filesystem.
struct DiscoveryContext final {
    Platform platform;
    QProcessEnvironment environment;
    QString homeDirectory;
    std::function<bool(const QString&)> isRunnableFile;
};

[[nodiscard]] DiscoveryContext systemDiscoveryContext();
// Forward slashes and no dot segments; a Windows UNC prefix is kept.
[[nodiscard]] QString normalizedPath(QString path, Platform platform);
[[nodiscard]] bool isAbsolute(const QString& path, Platform platform);
// Variable names are case-insensitive on Windows.
[[nodiscard]] QString environmentValue(const DiscoveryContext& context, const QString& key);
[[nodiscard]] QString joinedPath(const QString& directory, const QString& name, Platform platform);
[[nodiscard]] bool isRunnable(const DiscoveryContext& context, const QString& path);
// The first runnable `name` on the absolute PATH entries, else in `wellKnown`; empty if none.
[[nodiscard]] QString findOnPath(const DiscoveryContext& context, const QString& name,
                                 const QStringList& wellKnown);

} // namespace faifocode::daemon::cli_discovery
