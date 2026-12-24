#pragma once

#include "cloud/CloudCrypto.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>

// The sealed names of a machine's worktree catalogue. One key per machine, wrapped to each paired
// device like a session key, seals one envelope per worktree. tests/fixtures/worktree-catalog holds
// vectors of this format for every client.
namespace faifocode::daemon {

struct WorktreeCatalogScope {
    QString workspaceId;
    QString machineId;
    int machineKeyVersion{0};
    qint64 generation{0};
};

// The name the catalogue key is stored and wrapped under, in place of a session id.
[[nodiscard]] QString worktreeCatalogId(const QString& machineId);
[[nodiscard]] QString worktreeCatalogKeyId(const QString& machineId, qint64 generation);

// What the signature and the cipher bind an envelope to: this row of this machine under this key.
[[nodiscard]] QByteArray worktreeMetadataAssociatedData(const WorktreeCatalogScope& scope,
                                                        const QString& repositoryId,
                                                        const QString& worktreeId);
// The sealed content of a catalogue row. Labels are cut at a character so that no name can make
// the envelope larger than the relay accepts.
[[nodiscard]] QByteArray worktreeMetadataPlaintext(const QJsonObject& row);

// `encryptedMetadata` of a catalogue row, or empty on failure. The key must already be held:
// CloudCrypto makes a missing one, and a new key needs a new generation.
[[nodiscard]] QJsonObject sealWorktreeMetadata(CloudCrypto& crypto,
                                               const WorktreeCatalogScope& scope,
                                               const QJsonObject& row, QString* error = nullptr);

} // namespace faifocode::daemon
