#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

namespace faifocode::daemon::compat {

// Provider CLI compatibility (ADR 0015): the supported range of each user-installed CLI comes
// from provider-compatibility.json; a detected version maps to one support status.
enum class SupportStatus {
    Supported, // within [minimum, newest tested]
    Newer,     // above the newest tested version: runs, with a warning
    Outdated,  // below the minimum: the provider is not started
    Unknown,   // the version could not be read: runs, with a warning
    Missing,   // no executable was found
    Bundled,   // shipped inside FaifoCode (Claude), so always the tested version
};

[[nodiscard]] QString statusName(SupportStatus status);

// Dotted numeric version: "codex-cli 0.154.0" -> 0.154.0, "2026.09.18-9a7762b" -> 2026.9.18.
struct Version final {
    QList<int> parts;
    [[nodiscard]] bool isValid() const noexcept { return !parts.isEmpty(); }
    [[nodiscard]] QString toString() const;
};
[[nodiscard]] Version parseVersion(const QString& text);
// Missing trailing parts count as zero, so 1.2 == 1.2.0.
[[nodiscard]] int compare(const Version& left, const Version& right);

// A range of CLI versions that share one wire format and a baseline capability set. A dialect
// covers versions from `from` up to the next dialect's `from`.
struct Dialect final {
    QString id;
    Version from;
    QStringList capabilities;
};

struct Policy final {
    QString provider;
    QString name;
    Version minimum;
    Version newestTested;
    QStringList tested;
    // `{tested}` in the manifest's commands is already replaced by `newestTested`.
    QString installCommand;
    QString windowsInstallCommand;
    QString updateCommand;
    // A package manager that picks the version itself: its installs are updated through it.
    QString homebrewUpdateCommand;
    QString wingetUpdateCommand;
    // The vendor's own update command takes no version: it cannot go back to the tested one.
    bool updatesToLatestOnly{false};
    // What a Windows terminal runs instead: PowerShell refuses the `.ps1` a bare name picks.
    QString windowsUpdateCommand;
    // For a CLI whose name other programs also use: what `--version` must print to be this one.
    QString identityPattern;
    // Captures the version to compare when it is not the first dotted number printed.
    QString versionPattern;
    // An install whose version line contains the marker is updated with another command.
    QString updateMarker;
    QString markedUpdateCommand;
    // Ascending by `from`.
    QList<Dialect> dialects;
    // Bundled runtimes (Claude) have no version range, only capabilities.
    bool bundled{false};
    QStringList capabilities;
    [[nodiscard]] bool isValid() const noexcept { return minimum.isValid(); }
    // What installs a missing CLI on this system.
    [[nodiscard]] QString installCommandForHost() const;
    // Whether Homebrew or WinGet installed `executable` and has its own update command here.
    [[nodiscard]] bool packageManaged(const QString& executable) const;
    // Homebrew and WinGet installs are updated through them, everything else through the
    // default command.
    [[nodiscard]] QString updateCommandFor(const QString& executable) const;
    // The dialect for `version`; an unreadable version uses the newest dialect. Null when the
    // version is below every dialect or none is declared.
    [[nodiscard]] const Dialect* dialectFor(const Version& version) const;
    // Before a version probe answers, assume the newest dialect (or the bundled list). A provider
    // without any declared capabilities is not gated.
    [[nodiscard]] bool baselineSupports(const QString& capability) const;
};
// Empty (invalid) policy for providers without a manifest entry.
[[nodiscard]] Policy policy(const QString& provider);
// Tests: evaluate against a manifest document instead of the built-in one.
[[nodiscard]] Policy policyFrom(const QJsonObject& manifest, const QString& provider);

struct Runtime final {
    QString provider;
    QString name;
    QString executable;
    QString version;
    SupportStatus status{SupportStatus::Unknown};
    QString minimum;
    QString newestTested;
    // "older", "same" or "newer" than `newestTested`; empty when either is unknown.
    QString againstTested;
    QString updateCommand;
    // User-facing explanation; empty when the status needs none.
    QString message;
    // Bundled runtimes list their component versions (for Claude: SDK and Claude Code).
    QJsonObject components;
    // Claude only: where its SDK and Claude Code come from, and for a user's install the commands
    // readiness shows (docs/decisions/2026-12-25-claude-user-installed-pair.md).
    QJsonObject pair;
    QJsonObject commands;
    // Dialect id and the capabilities of this runtime (ADR 0015 §3), sorted.
    QString dialect;
    QStringList capabilities;
    // The program under this name is another one (Policy::identityPattern); it is not started.
    bool foreign{false};
    // Its file is there, but the version check could not start it; `message` says why.
    bool unstartable{false};
    // Unstartable because the file is known to be broken: only installing it again helps.
    bool brokenFile{false};
    [[nodiscard]] bool blocksLaunch() const noexcept {
        return foreign || unstartable || status == SupportStatus::Outdated;
    }
    [[nodiscard]] bool supports(const QString& capability) const {
        return capabilities.contains(capability);
    }
    [[nodiscard]] QJsonObject toJson() const;
};

// `versionOutput` is what `<cli> --version` printed; empty when the probe failed.
[[nodiscard]] Runtime evaluate(const Policy& policy, const QString& executable,
                               const QString& versionOutput);
[[nodiscard]] Runtime missing(const Policy& policy);
// A CLI whose file is there but cannot be started is reported as missing, with one of these.
// The file is known to be broken, so only installing it again helps.
[[nodiscard]] QString brokenProgramMessage(const QString& name);
// The launch failed, maybe only for now: a file held by an update or a scanner, no process left.
[[nodiscard]] QString launchFailureMessage(const QString& name, const QString& reason);
// The Claude sidecar records its SDK version in runtime.json next to index.mjs.
[[nodiscard]] Runtime bundledClaude(const QString& sidecarEntry);
// Tests: the same against a manifest document.
[[nodiscard]] Runtime bundledClaude(const QString& sidecarEntry, const Policy& policy);

} // namespace faifocode::daemon::compat
