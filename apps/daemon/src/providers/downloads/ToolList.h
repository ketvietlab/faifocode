#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <optional>

// The list of tested agent tool versions built into FaifoEngine
// (docs/decisions/2026-12-25-agent-tool-downloads.md). It is never fetched at run time.
namespace faifocode::daemon::downloads {

struct PinnedFile final {
    QString path;
    QByteArray sha256;
};

// One archive: where it comes from and what it must contain.
struct Package final {
    QString version;
    QString url;
    qint64 size{0};
    qint64 unpackedSize{0};
    QByteArray sha512;
    QByteArray treeSha256;
    // Relative to the unpacked package; empty for a package without one (the Agent SDK).
    QString executable;
    QByteArray executableSha256;
    QStringList signers;
    QList<PinnedFile> pinnedFiles;
};

// One tested version of an agent. Claude is a pair: the SDK and the executable's package.
struct Release final {
    QString version;
    std::optional<Package> sdk;
    QMap<QString, Package> platforms;
};

struct AgentEntry final {
    // Named in the consent the first download needs.
    QString vendor;
    QString termsUrl;
    QStringList enabledOn;
    Release current;
    QList<Release> alsoSupported;
};

struct ToolList final {
    QMap<QString, AgentEntry> agents;
};

// The machine a copy is chosen for: the architecture of this build, not of the machine.
struct Host final {
    QString system; // macos, linux, windows
    QString arch;   // arm64, x64
    [[nodiscard]] QString platform() const { return system + u'-' + arch; }
    [[nodiscard]] static Host current();
};

// False and `error` set when any entry is incomplete: a list is used whole or not at all.
// `allowHttp` is for tests, whose server has no certificate; the built-in list requires HTTPS.
[[nodiscard]] bool parseToolList(const QByteArray& json, ToolList* list, QString* error,
                                 bool allowHttp = false);

// The list compiled into the engine.
[[nodiscard]] ToolList builtInToolList();

// Whether downloads of `agent` are on for `host`: `enabled_on` of the list, or in a development
// build the comma-separated `override` (FAIFOCODE_AGENT_DOWNLOADS).
[[nodiscard]] bool downloadEnabled(const ToolList& list, const QString& agent, const Host& host,
                                   const QString& override = {}, bool developmentBuild = false);

} // namespace faifocode::daemon::downloads
