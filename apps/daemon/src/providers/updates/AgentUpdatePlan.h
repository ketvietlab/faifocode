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

// Ends the name of a sidecar copy's folder until its install is complete.
inline constexpr QLatin1StringView sidecarStagingSuffix{".partial"};

// The Claude sidecar a dev build updated, under `root` (the daemon's
// `agent-updates/claude-sidecar`):
//
//   root/current       the version in use, one line
//   root/<version>/    the bundled sidecar's files, the newer SDK in node_modules, runtime.json
//   root/<version>.partial/   a copy npm is still installing into
//
// The updated copy is used only while the bundled sidecar's files are those it was copied from
// (runtime.json `source`) and its SDK is newer than the bundled one, so a newer app, whose
// sidecar changed, is never run with the scripts of an older one.
void setUpdatedSidecarRoot(const QString& root);
[[nodiscard]] QString updatedSidecarRoot();
[[nodiscard]] QString updatedSidecarEntry(const QString& bundledEntry);

// The entries of `root` nobody needs any more: copies older than the one before `current`, and
// staging folders an interrupted install left. The copy before `current` is the newest one older
// than it, so it is known without a record of the last install; a copy newer than `current`
// stays too, since npm can take a release back and leave the previous copy the newer one.
//
// The copy that `runningEntry` (the running sidecar's index.mjs, or empty) is in stays whatever
// its version. Only folders the updater made count, as a copy to keep or to remove: their
// runtime.json names the sidecar and the version the folder is named after. The list is empty when
// `current` cannot be read or names no copy, or `runningEntry` cannot be found.
[[nodiscard]] QStringList unneededSidecarCopies(const QString& root, const QString& runningEntry);
// Removes the copy `name` of `root`, its runtime.json after node_modules, so that a removal cut
// short is recognised and finished later. The folder may have been replaced since it was listed:
// a link, or a folder the updater did not make, is left alone and the answer is false.
bool removeSidecarCopy(const QString& root, const QString& name);

// The sidecar files copied from the bundle, without node_modules and runtime.json.
[[nodiscard]] QStringList sidecarSourceFiles(const QString& bundledDirectory);
// A digest of those files' names and contents.
[[nodiscard]] QString sidecarSource(const QString& bundledDirectory);
// The SDK version a sidecar directory runs: runtime.json, else node_modules.
[[nodiscard]] QString sidecarSdkVersion(const QString& directory);
// runtime.json for a staging folder, so that one an interrupted install leaves is recognised.
[[nodiscard]] QJsonObject stagingSidecarRuntime(const QString& version);
// runtime.json for an updated copy, from the SDK npm installed into it.
[[nodiscard]] QJsonObject updatedSidecarRuntime(const QString& directory, const QString& source);

} // namespace faifocode::daemon::agent_updates
