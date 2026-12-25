#pragma once
// A paired device reading a machine's sealed worktree names: the checks of the format, in order.
// Each check returns its name when it fails, which is `failedCheck` in
// tests/fixtures/worktree-catalog.
#include "cloud/WorktreeCatalogSeal.h"

#include <QJsonDocument>

#include <utility>

struct CatalogMachine {
    QString workspaceId;
    QString id;
    int keyVersion{0};
    QByteArray signingPublicKey;
    // The newest catalogue generation the device knows of.
    qint64 generation{0};
};

class WorktreeCatalogReader final {
  public:
    WorktreeCatalogReader(faifocode::daemon::CredentialStore* store, QString deviceId,
                          const int keyVersion)
        : crypto_(store), deviceId_(std::move(deviceId)), keyVersion_(keyVersion) {}

    // Empty when the key is genuine and now held.
    [[nodiscard]] QString acceptKey(const CatalogMachine& machine, const QJsonObject& wrapped) {
        using namespace faifocode::daemon;
        if (wrapped.value("sessionId").toString() != worktreeCatalogId(machine.id))
            return "catalog";
        if (wrapped.value("sessionGeneration").toInteger() != machine.generation)
            return "generation";
        if (wrapped.value("senderDeviceId").toString() != machine.id ||
            wrapped.value("senderKeyVersion").toInt() != machine.keyVersion)
            return "sender";
        if (wrapped.value("recipientDeviceId").toString() != deviceId_ ||
            wrapped.value("recipientKeyVersion").toInt() != keyVersion_)
            return "recipient";
        if (!crypto_.importSessionKey(wrapped, machine.signingPublicKey, deviceId_, keyVersion_))
            return "signature";
        return {};
    }

    // Empty when the names are genuine, and then in `names`.
    [[nodiscard]] QString open(const CatalogMachine& machine, const QString& repositoryId,
                               const QString& worktreeId, const QJsonObject& encryptedMetadata,
                               QJsonObject* names) {
        using namespace faifocode::daemon;
        const auto content = encryptedMetadata.value("content").toObject();
        if (content.value("senderDeviceId").toString() != machine.id ||
            content.value("senderKeyVersion").toInt() != machine.keyVersion)
            return "sender";
        if (content.value("keyEpoch").toInt() != 1 ||
            content.value("keyId").toString() !=
                worktreeCatalogKeyId(machine.id, machine.generation))
            return "key";
        const WorktreeCatalogScope scope{machine.workspaceId, machine.id, machine.keyVersion,
                                         machine.generation};
        const auto plaintext = crypto_.decrypt(
            content, worktreeMetadataAssociatedData(scope, repositoryId, worktreeId),
            machine.signingPublicKey, worktreeCatalogId(machine.id), machine.generation);
        // One answer for a bad signature, a missing key and a failed decryption.
        if (plaintext.isEmpty())
            return "signature";
        const auto opened = QJsonDocument::fromJson(plaintext).object();
        if (opened.value("repositoryId").toString() != repositoryId ||
            opened.value("worktreeId").toString() != worktreeId)
            return "contentIds";
        *names = opened;
        return {};
    }

  private:
    faifocode::daemon::CloudCrypto crypto_;
    QString deviceId_;
    int keyVersion_{0};
};
