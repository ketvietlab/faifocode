#include "cloud/WorktreeCatalogSeal.h"

#include <QJsonArray>
#include <QJsonDocument>

namespace faifocode::daemon {
namespace {

constexpr int catalogKeyEpoch = 1;
constexpr qsizetype maximumLabelBytes = 512;
// The relay takes 4 KiB of ciphertext. This is that size in base64url too.
constexpr qsizetype maximumPlaintextBytes = 3072;

QString cutAtCharacter(const QString& text, const qsizetype maximumBytes) {
    const QByteArray utf8 = text.toUtf8();
    if (utf8.size() <= maximumBytes)
        return text;
    qsizetype end = maximumBytes;
    // 10xxxxxx continues a character that began before the cut.
    while (end > 0 && (static_cast<unsigned char>(utf8.at(end)) & 0xC0U) == 0x80U)
        --end;
    return QString::fromUtf8(utf8.first(end));
}

} // namespace

QString worktreeCatalogId(const QString& machineId) {
    return QStringLiteral("worktree-catalog:") + machineId;
}

QString worktreeCatalogKeyId(const QString& machineId, const qint64 generation) {
    return QStringLiteral("%1:%2:%3")
        .arg(worktreeCatalogId(machineId), QString::number(generation),
             QString::number(catalogKeyEpoch));
}

QByteArray worktreeMetadataAssociatedData(const WorktreeCatalogScope& scope,
                                          const QString& repositoryId, const QString& worktreeId) {
    // The first element is a protocol constant that outlived the rename (ADR 0141).
    return CloudCrypto::canonical({QStringLiteral("ketplus"), 2,
                                   QStringLiteral("worktree-metadata"), scope.workspaceId,
                                   scope.machineId, repositoryId, worktreeId,
                                   worktreeCatalogKeyId(scope.machineId, scope.generation),
                                   catalogKeyEpoch, scope.machineId, scope.machineKeyVersion});
}

QByteArray worktreeMetadataPlaintext(const QJsonObject& row) {
    QByteArray plaintext;
    // JSON escapes can make a label several times longer than its bytes, so the limit shrinks
    // until the whole content fits.
    for (qsizetype limit = maximumLabelBytes; limit > 0; limit /= 2) {
        QJsonObject content;
        for (const auto* id : {"repositoryId", "worktreeId"})
            content.insert(QLatin1String(id), row.value(QLatin1String(id)).toString());
        for (const auto* label : {"repositoryLabel", "worktreeLabel"})
            content.insert(QLatin1String(label),
                           cutAtCharacter(row.value(QLatin1String(label)).toString(), limit));
        plaintext = QJsonDocument(content).toJson(QJsonDocument::Compact);
        if (plaintext.size() <= maximumPlaintextBytes)
            break;
    }
    return plaintext;
}

QJsonObject sealWorktreeMetadata(CloudCrypto& crypto, const WorktreeCatalogScope& scope,
                                 const QJsonObject& row, QString* error) {
    const QByteArray associatedData =
        worktreeMetadataAssociatedData(scope, row.value(QStringLiteral("repositoryId")).toString(),
                                       row.value(QStringLiteral("worktreeId")).toString());
    const QJsonObject content = crypto.encrypt(
        worktreeMetadataPlaintext(row), associatedData, worktreeCatalogId(scope.machineId),
        scope.generation, catalogKeyEpoch, scope.machineId, scope.machineKeyVersion, error);
    return content.isEmpty() ? QJsonObject{} : QJsonObject{{QStringLiteral("content"), content}};
}

} // namespace faifocode::daemon
