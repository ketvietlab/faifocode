#pragma once

#include <QJsonObject>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

namespace faifocode::daemon::agent_updates {

// Dev builds only (docs/decisions/2026-12-15-dev-build-agent-updates.md): true when this build
// was configured with agent updates and FAIFOCODE_DISABLE_AGENT_UPDATES is not set.
[[nodiscard]] bool compiledIn();
[[nodiscard]] bool enabled(const QProcessEnvironment& environment);

// How the CLI at an executable path was installed, and so how it is updated.
struct InstallMethod final {
    enum class Kind { Unknown, NpmGlobal, HomebrewFormula, HomebrewCask };
    Kind kind{Kind::Unknown};
    // NpmGlobal: npm's global prefix (`<prefix>/lib/node_modules/<package>`).
    QString prefix;
    // HomebrewFormula / HomebrewCask: the formula or cask name, and Homebrew's prefix.
    QString name;
};

// `canonicalExecutable` is the CLI with every link resolved. Windows npm installs are Unknown:
// their `.cmd` shims would run npm through cmd.exe.
[[nodiscard]] InstallMethod installMethod(const QString& canonicalExecutable,
                                          const QString& package);

// The version in `<prefix>/lib/node_modules/<package>/package.json`, empty when unreadable.
[[nodiscard]] QString npmGlobalVersion(const QString& prefix, const QString& package);

// Numeric dotted comparison; a pre-release suffix sorts before its release. -1, 0 or 1.
[[nodiscard]] int compareVersions(const QString& left, const QString& right);

// The first line of `npm view <package> version` output that looks like a version.
[[nodiscard]] QString parsedVersion(const QString& output);

// The Claude sidecar a dev build updated, under `root` (the daemon's
// `agent-updates/claude-sidecar`):
//
//   root/current       the version in use, one line
//   root/<version>/    the bundled sidecar's files, the newer SDK in node_modules, runtime.json
//
// The updated copy is used only while the bundled sidecar's files are those it was copied from
// (runtime.json `source`) and its SDK is newer than the bundled one, so a newer app, whose
// sidecar changed, is never run with the scripts of an older one.
void setUpdatedSidecarRoot(const QString& root);
[[nodiscard]] QString updatedSidecarRoot();
[[nodiscard]] QString updatedSidecarEntry(const QString& bundledEntry);

// The sidecar files copied from the bundle, without node_modules and runtime.json.
[[nodiscard]] QStringList sidecarSourceFiles(const QString& bundledDirectory);
// A digest of those files' names and contents.
[[nodiscard]] QString sidecarSource(const QString& bundledDirectory);
// The SDK version a sidecar directory runs: runtime.json, else node_modules.
[[nodiscard]] QString sidecarSdkVersion(const QString& directory);
// runtime.json for an updated copy, from the SDK npm installed into it.
[[nodiscard]] QJsonObject updatedSidecarRuntime(const QString& directory, const QString& source);

} // namespace faifocode::daemon::agent_updates
