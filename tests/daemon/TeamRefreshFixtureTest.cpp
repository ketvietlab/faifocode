// The shared JSON of team refresh, tests/daemon/fixtures/team-refresh-v1.json. Its sealed session
// metadata is written by the code the daemon seals with, from public test keys.
// Print it again with FAIFOCODE_PRINT_TEAM_REFRESH_SEAL=1.
#include "RepeatableRandom.h"
#include "cloud-privacy/MemoryCredentials.h"
#include "cloud/CloudCrypto.h"
#include "cloud/CredentialStore.h"
#include "cloud/CryptoPrimitives.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <QtTest>

#include <openssl/evp.h>

using namespace faifocode::daemon;
namespace primitives = faifocode::control_crypto;

namespace {

const QString workspaceId = QStringLiteral("workspace-synthetic");
const QString machineId = QStringLiteral("machine-synthetic");
const QString sessionId = QStringLiteral("session-dev-1");
constexpr int machineKeyVersion = 1;
constexpr qint64 generation = 1;
constexpr qint64 cursor = 1850;
constexpr qint64 turnSequence = 12;

QString seed(const QString& use) {
    return QStringLiteral("faifocode public test key v1/%1/%2").arg(machineId, use);
}

QByteArray testKey(const QString& use) {
    return QCryptographicHash::hash(seed(use).toUtf8(), QCryptographicHash::Sha256);
}

QString encoded(const QByteArray& bytes) {
    return QString::fromLatin1(primitives::base64Url(bytes));
}

QByteArray associatedData() {
    return CloudCrypto::canonical({QStringLiteral("ketplus"), 2, QStringLiteral("session-metadata"),
                                   workspaceId, machineId, sessionId, generation, cursor,
                                   turnSequence, QStringLiteral("%1:1:1").arg(sessionId), 1,
                                   machineId, machineKeyVersion});
}

QJsonObject seal(CloudCrypto& crypto, const QJsonObject& metadata) {
    const RepeatableRandom random(QStringLiteral("team-refresh-session-metadata"));
    return crypto.encrypt(QJsonDocument(metadata).toJson(QJsonDocument::Compact), associatedData(),
                          sessionId, generation, 1, machineId, machineKeyVersion);
}

} // namespace

class TeamRefreshFixtureTest final : public QObject {
    Q_OBJECT

  private slots:
    void theSealedMetadataCarriesTheHistoryFloor() {
        QFile input(QStringLiteral(FAIFOCODE_TEAM_REFRESH_FIXTURE));
        QVERIFY2(input.open(QIODevice::ReadOnly), qPrintable(input.errorString()));
        const QJsonObject fixture = QJsonDocument::fromJson(input.readAll()).object();
        const auto metadata = fixture.value(QStringLiteral("sessionMetadataPlaintext")).toObject();

        // What the daemon always seals; a client's reader refuses metadata without them.
        QVERIFY(!metadata.value(QStringLiteral("branch")).toString().isEmpty());
        QVERIFY(!metadata.value(QStringLiteral("machineName")).toString().isEmpty());
        QVERIFY(metadata.value(QStringLiteral("worktreeExists")).isBool());

        r03::resetCredentials();
        const QString sessionAccount =
            QStringLiteral("session-key-%1-%2-1")
                .arg(QString::fromLatin1(
                    QCryptographicHash::hash(sessionId.toUtf8(), QCryptographicHash::Sha256)
                        .toHex()))
                .arg(generation);
        r03::credentials.insert(machineId + QStringLiteral("/signing-private-key"),
                                testKey(QStringLiteral("signing")));
        r03::credentials.insert(machineId + '/' + sessionAccount,
                                testKey(QStringLiteral("session")));
        CredentialStore store(machineId);
        CloudCrypto crypto(&store);

        const QByteArray signingKey =
            primitives::publicKey(testKey(QStringLiteral("signing")), EVP_PKEY_ED25519);
        const QJsonObject expected{
            {QStringLiteral("workspaceId"), workspaceId},
            {QStringLiteral("machine"),
             QJsonObject{{QStringLiteral("id"), machineId},
                         {QStringLiteral("keyVersion"), machineKeyVersion},
                         {QStringLiteral("signingKeySeed"), seed(QStringLiteral("signing"))},
                         {QStringLiteral("signingPublicKey"), encoded(signingKey)}}},
            {QStringLiteral("sessionKeySeed"), seed(QStringLiteral("session"))},
            {QStringLiteral("sessionId"), sessionId},
            {QStringLiteral("generation"), generation},
            {QStringLiteral("associatedData"), encoded(associatedData())},
            {QStringLiteral("metadata"),
             QJsonObject{{QStringLiteral("cursor"), cursor},
                         {QStringLiteral("turnSequence"), turnSequence},
                         {QStringLiteral("content"), seal(crypto, metadata)}}}};
        if (qEnvironmentVariableIsSet("FAIFOCODE_PRINT_TEAM_REFRESH_SEAL"))
            QTextStream(stdout) << QJsonDocument(expected).toJson() << Qt::endl;

        const auto held = fixture.value(QStringLiteral("sealedSessionMetadata")).toObject();
        QCOMPARE(held, expected);
        const auto content = held.value(QStringLiteral("metadata"))
                                 .toObject()
                                 .value(QStringLiteral("content"))
                                 .toObject();
        const QByteArray opened =
            crypto.decrypt(content, associatedData(), signingKey, sessionId, generation);
        QCOMPARE(QJsonDocument::fromJson(opened).object(), metadata);
    }
};

QTEST_GUILESS_MAIN(TeamRefreshFixtureTest)
#include "TeamRefreshFixtureTest.moc"
