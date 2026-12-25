// The shared vectors of the sealed worktree catalogue, tests/fixtures/worktree-catalog/v1.json.
// The file is written by the code the daemon seals with, so a change to the format shows here.
// Write it again with FAIFOCODE_WRITE_WORKTREE_CATALOG_FIXTURE=1.
#define OPENSSL_SUPPRESS_DEPRECATED // RAND_METHOD, for a file that comes out the same every time
#include "WorktreeCatalogReader.h"
#include "cloud-privacy/MemoryCredentials.h"
#include "cloud/CryptoPrimitives.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QtTest>

#include <openssl/evp.h>
#include <openssl/rand.h>

#include <algorithm>

using namespace faifocode::daemon;
namespace primitives = faifocode::control_crypto;

namespace {

constexpr qint64 catalogGeneration = 1800000000;

QByteArray testKey(const QString& seed) {
    return QCryptographicHash::hash(seed.toUtf8(), QCryptographicHash::Sha256);
}

// While one is alive, OpenSSL's random bytes are SHA-256 of a label and a counter. Each envelope
// has its own label, so adding one leaves the others as they are.
class RepeatableRandom final {
  public:
    explicit RepeatableRandom(const QString& label) {
        label_ = label.toUtf8();
        counter_ = 0;
        static const RAND_METHOD method{nullptr, bytes, nullptr, nullptr, bytes, ready};
        RAND_set_rand_method(&method);
    }
    ~RepeatableRandom() { RAND_set_rand_method(nullptr); }
    Q_DISABLE_COPY_MOVE(RepeatableRandom)

  private:
    static int ready() { return 1; }
    static int bytes(unsigned char* target, const int size) {
        for (int written = 0; written < size;) {
            const auto block = QCryptographicHash::hash(
                label_ + ':' + QByteArray::number(counter_++), QCryptographicHash::Sha256);
            const int part = std::min(size - written, int(block.size()));
            std::copy_n(block.constData(), part, target + written);
            written += part;
        }
        return 1;
    }
    static inline QByteArray label_;
    static inline int counter_{0};
};

struct Party {
    QString id;
    int keyVersion{1};

    [[nodiscard]] QString seed(const QString& use) const {
        return QStringLiteral("faifocode public test key v1/%1/%2").arg(id, use);
    }
    [[nodiscard]] QJsonObject publicKeys() const {
        const auto encoded = [](const QByteArray& key) {
            return QString::fromLatin1(primitives::base64Url(key));
        };
        return {{"signingPublicKey",
                 encoded(primitives::publicKey(testKey(seed("signing")), EVP_PKEY_ED25519))},
                {"agreementPublicKey",
                 encoded(primitives::publicKey(testKey(seed("agreement")), EVP_PKEY_X25519))}};
    }
    [[nodiscard]] QJsonObject description() const {
        QJsonObject result{{"id", id},
                           {"keyVersion", keyVersion},
                           {"signingKeySeed", seed("signing")},
                           {"agreementKeySeed", seed("agreement")}};
        const auto keys = publicKeys();
        for (auto it = keys.begin(); it != keys.end(); ++it)
            result.insert(it.key(), it.value());
        return result;
    }
    [[nodiscard]] QJsonObject recipient() const {
        return {{"id", id}, {"keyVersion", keyVersion}, {"keys", publicKeys()}};
    }
};

const QString workspaceId = QStringLiteral("workspace_00000000-0000-4000-8000-000000000001");
const Party machine{QStringLiteral("machine_00000000-0000-4000-8000-000000000002"), 3};
const Party otherMachine{QStringLiteral("machine_00000000-0000-4000-8000-000000000003"), 1};
const Party device{QStringLiteral("device_00000000-0000-4000-8000-000000000004"), 2};
const Party otherDevice{QStringLiteral("device_00000000-0000-4000-8000-000000000005"), 1};
const QString repositoryId = QStringLiteral("repository_sample");
const QString worktreeId = QStringLiteral("worktree_sample");

QString catalogKeySeed(const QString& machineId, const qint64 generation) {
    return QStringLiteral("faifocode public test key v1/%1/catalog/%2")
        .arg(machineId)
        .arg(generation);
}

// The credential store of a party: its private keys, and the catalogue keys of `machines`.
void holdKeys(const Party& party, const QStringList& machineIds) {
    const auto hold = [&party](const QString& account, const QString& seed) {
        r03::credentials.insert(party.id + '/' + account, testKey(seed));
    };
    hold("signing-private-key", party.seed("signing"));
    hold("agreement-private-key", party.seed("agreement"));
    for (const auto& id : machineIds) {
        const auto digest = QString::fromLatin1(
            QCryptographicHash::hash(worktreeCatalogId(id).toUtf8(), QCryptographicHash::Sha256)
                .toHex());
        for (const qint64 generation :
             {catalogGeneration - 1, catalogGeneration, catalogGeneration + 1})
            hold(QStringLiteral("session-key-%1-%2-1").arg(digest).arg(generation),
                 catalogKeySeed(id, generation));
    }
}

// As `signer` would write it while claiming to be `sender`: only a forgery has the two differ.
struct Sealer {
    explicit Sealer(const Party& sender, const Party& signer)
        : party(sender), store(signer.id), crypto(&store) {
        holdKeys(signer, {machine.id, otherMachine.id});
    }
    explicit Sealer(const Party& sender) : Sealer(sender, sender) {}

    QJsonObject key(const QString& label, const Party& recipient,
                    const qint64 generation = catalogGeneration, const QString& catalogOf = {}) {
        const RepeatableRandom random(label);
        auto wrapped =
            crypto.wrapSessionKey(worktreeCatalogId(catalogOf.isEmpty() ? party.id : catalogOf),
                                  generation, 1, recipient.recipient(), party.id, party.keyVersion);
        // Not signed, and the only field that is a clock reading.
        wrapped.insert("createdAt", "2027-01-15T08:00:00.000Z");
        return wrapped;
    }
    QJsonObject names(const QString& label, const QJsonObject& row,
                      const qint64 generation = catalogGeneration) {
        const RepeatableRandom random(label);
        return sealWorktreeMetadata(crypto, {workspaceId, party.id, party.keyVersion, generation},
                                    row);
    }

    Party party;
    CredentialStore store;
    CloudCrypto crypto;
};

QJsonObject row(const QString& repository, const QString& worktree, const QString& repositoryLabel,
                const QString& worktreeLabel) {
    return {{"repositoryId", repository},
            {"repositoryLabel", repositoryLabel},
            {"worktreeId", worktree},
            {"worktreeLabel", worktreeLabel}};
}

QString changedCharacter(QString base64) {
    base64[0] = base64.at(0) == 'A' ? 'B' : 'A';
    return base64;
}

QJsonObject keyCase(const QString& name, const QString& machineId, const QJsonObject& envelope,
                    const QString& failedCheck, const QString& reason) {
    QJsonObject result{{"name", name},
                       {"machineId", machineId},
                       {"expected", failedCheck.isEmpty() ? "accept" : "reject"},
                       {"reason", reason},
                       {"envelope", envelope}};
    if (!failedCheck.isEmpty())
        result.insert("failedCheck", failedCheck);
    return result;
}

QJsonArray wrappedKeys() {
    Sealer genuine(machine);
    QJsonArray cases;
    cases.append(keyCase("own_key", machine.id, genuine.key("own_key", device), {},
                         "Signed by the machine and wrapped for this device."));
    cases.append(keyCase("other_machine_key", otherMachine.id,
                         Sealer(otherMachine).key("other_machine_key", device), {},
                         "A second machine of the account has a key of its own."));
    cases.append(keyCase("for_other_device", machine.id,
                         genuine.key("for_other_device", otherDevice), "recipient",
                         "Wrapped for another paired device."));
    auto readdressed = genuine.key("readdressed", otherDevice);
    readdressed.insert("recipientDeviceId", device.id);
    readdressed.insert("recipientKeyVersion", device.keyVersion);
    cases.append(keyCase("readdressed", machine.id, readdressed, "signature",
                         "Wrapped for another device, then the recipient was rewritten."));
    auto olderDevice = device;
    olderDevice.keyVersion = device.keyVersion - 1;
    cases.append(keyCase("other_recipient_key_version", machine.id,
                         genuine.key("other_recipient_key_version", olderDevice), "recipient",
                         "Wrapped for an earlier key version of this device."));
    cases.append(keyCase("signed_by_other_machine", machine.id,
                         Sealer(machine, otherMachine).key("signed_by_other_machine", device),
                         "signature", "Names this machine, but another machine signed it."));
    cases.append(
        keyCase("catalog_of_other_machine", machine.id,
                genuine.key("catalog_of_other_machine", device, catalogGeneration, otherMachine.id),
                "catalog", "This machine signed a key for the catalogue of another machine."));
    cases.append(keyCase("older_generation", machine.id,
                         genuine.key("older_generation", device, catalogGeneration - 1),
                         "generation",
                         "Genuine, but older than the newest generation of this machine."));
    auto changed = genuine.key("ciphertext_changed", device);
    changed.insert("ciphertext", changedCharacter(changed.value("ciphertext").toString()));
    cases.append(keyCase("ciphertext_changed", machine.id, changed, "signature",
                         "One byte of the ciphertext was changed."));
    return cases;
}

QJsonObject namesCase(const QString& name, const QString& machineId, const QString& repository,
                      const QString& worktree, const QJsonObject& encryptedMetadata,
                      const QJsonObject& names, const QString& failedCheck, const QString& reason) {
    QJsonObject result{{"name", name},
                       {"machineId", machineId},
                       {"repositoryId", repository},
                       {"worktreeId", worktree},
                       {"expected", failedCheck.isEmpty() ? "accept" : "reject"},
                       {"reason", reason},
                       {"encryptedMetadata", encryptedMetadata}};
    if (!failedCheck.isEmpty()) {
        result.insert("failedCheck", failedCheck);
        return result;
    }
    result.insert("names", names);
    const Party& sender = machineId == machine.id ? machine : otherMachine;
    result.insert(
        "associatedData",
        QString::fromUtf8(worktreeMetadataAssociatedData(
            {workspaceId, sender.id, sender.keyVersion, catalogGeneration}, repository, worktree)));
    return result;
}

QJsonArray worktrees() {
    Sealer genuine(machine);
    const auto plain = row(repositoryId, worktreeId, "sample-app", "sample-app-login");
    QJsonArray cases;
    const auto accept = [&](const QString& name, const QString& repositoryLabel,
                            const QString& worktreeLabel, const QString& reason) {
        const auto repository = QStringLiteral("repository_") + name;
        const auto worktree = QStringLiteral("worktree_") + name;
        const auto entry = row(repository, worktree, repositoryLabel, worktreeLabel);
        cases.append(namesCase(name, machine.id, repository, worktree, genuine.names(name, entry),
                               QJsonDocument::fromJson(worktreeMetadataPlaintext(entry)).object(),
                               {}, reason));
    };
    accept("plain", "sample-app", "sample-app-login", "Plain names.");
    accept("vietnamese", QStringLiteral("Ứng dụng mẫu"), QStringLiteral("Sửa lỗi đăng nhập"),
           "Names outside ASCII.");
    accept("json_escapes", QStringLiteral("a \"quoted\" name"), QStringLiteral("back\\slash/tab\t"),
           "Names that JSON escapes.");
    accept("long", QStringLiteral("ệ").repeated(200),
           QLatin1Char('a') + QStringLiteral("\U0001F600").repeated(200),
           "Longer names are cut to at most 512 bytes of UTF-8, never inside a character.");
    cases.append(namesCase("other_machine", otherMachine.id, repositoryId, worktreeId,
                           Sealer(otherMachine).names("other_machine", plain), plain, {},
                           "A worktree of the second machine, sealed with that machine's key."));

    const auto reject = [&](const QString& name, const QString& machineId,
                            const QString& repository, const QString& worktree,
                            const QJsonObject& encryptedMetadata, const QString& failedCheck,
                            const QString& reason) {
        cases.append(namesCase(name, machineId, repository, worktree, encryptedMetadata, {},
                               failedCheck, reason));
    };
    reject("moved_to_other_worktree", machine.id, repositoryId, "worktree_other",
           genuine.names("moved_to_other_worktree", plain), "signature",
           "A genuine envelope of worktree_sample, shown for another worktree.");
    reject("moved_to_other_repository", machine.id, "repository_other", worktreeId,
           genuine.names("moved_to_other_repository", plain), "signature",
           "A genuine envelope of repository_sample, shown for another repository.");
    reject("moved_to_other_machine", otherMachine.id, repositoryId, worktreeId,
           genuine.names("moved_to_other_machine", plain), "sender",
           "A genuine envelope of the first machine, shown for the second.");
    auto relabelled =
        genuine.names("relabelled_for_other_machine", plain).value("content").toObject();
    relabelled.insert("senderDeviceId", otherMachine.id);
    relabelled.insert("senderKeyVersion", otherMachine.keyVersion);
    relabelled.insert("keyId", worktreeCatalogKeyId(otherMachine.id, catalogGeneration));
    reject("relabelled_for_other_machine", otherMachine.id, repositoryId, worktreeId,
           {{"content", relabelled}}, "signature",
           "As above, with the sender and the key id rewritten to the second machine's.");
    reject("unknown_key", machine.id, repositoryId, worktreeId,
           genuine.names("unknown_key", plain, catalogGeneration + 1), "key",
           "Genuine, but sealed with a key this device was not given.");
    auto changed = genuine.names("ciphertext_changed", plain).value("content").toObject();
    changed.insert("ciphertext", changedCharacter(changed.value("ciphertext").toString()));
    reject("ciphertext_changed", machine.id, repositoryId, worktreeId, {{"content", changed}},
           "signature", "One byte of the ciphertext was changed.");
    reject("signed_by_other_machine", machine.id, repositoryId, worktreeId,
           Sealer(machine, otherMachine).names("signed_by_other_machine", plain), "signature",
           "Sealed with this machine's key and naming it, but another machine signed it.");
    // Not something the daemon can produce: the content names another worktree than its envelope.
    {
        const RepeatableRandom random("content_ids_differ");
        const auto other = row(repositoryId, "worktree_other", "sample-app", "another-name");
        const auto content = genuine.crypto.encrypt(
            worktreeMetadataPlaintext(other),
            worktreeMetadataAssociatedData(
                {workspaceId, machine.id, machine.keyVersion, catalogGeneration}, repositoryId,
                worktreeId),
            worktreeCatalogId(machine.id), catalogGeneration, 1, machine.id, machine.keyVersion);
        reject("content_ids_differ", machine.id, repositoryId, worktreeId, {{"content", content}},
               "contentIds", "Signed and readable, but the content names another worktree.");
    }
    return cases;
}

QJsonObject fixture() {
    r03::resetCredentials();
    const auto described = [](const Party& party) {
        auto result = party.description();
        result.insert("catalogGeneration", catalogGeneration);
        result.insert("catalogKeyId", worktreeCatalogKeyId(party.id, catalogGeneration));
        result.insert("catalogKeySeed", catalogKeySeed(party.id, catalogGeneration));
        return result;
    };
    return {
        {"description",
         "Public test vectors of the sealed worktree names. Every key here is published for tests "
         "and must never be used for anything else. A private key is the SHA-256 of the UTF-8 text "
         "of its seed: a raw Ed25519 seed for signing, a raw X25519 private key for agreement, an "
         "AES-256 key for a catalogue. The reader is `device`. It first takes `wrappedKeys` in "
         "order, then opens `worktrees`. `failedCheck` is the first check that fails when checks "
         "run in the order of `checks`; an app may use another order as long as it rejects."},
        {"checks",
         QJsonObject{{"wrappedKeys",
                      QJsonArray{"catalog", "generation", "sender", "recipient", "signature"}},
                     {"worktrees", QJsonArray{"sender", "key", "signature", "contentIds"}}}},
        {"version", 1},
        {"workspaceId", workspaceId},
        {"machines", QJsonArray{described(machine), described(otherMachine)}},
        {"device", device.description()},
        {"wrappedKeys", wrappedKeys()},
        {"worktrees", worktrees()}};
}

QHash<QString, CatalogMachine> machinesOf(const QJsonObject& file) {
    QHash<QString, CatalogMachine> machines;
    for (const auto& value : file.value("machines").toArray()) {
        const auto entry = value.toObject();
        const auto id = entry.value("id").toString();
        machines.insert(id, {file.value("workspaceId").toString(), id,
                             entry.value("keyVersion").toInt(),
                             CloudCrypto::fromBase64Url(entry.value("signingPublicKey").toString()),
                             entry.value("catalogGeneration").toInteger()});
    }
    return machines;
}

} // namespace

class WorktreeCatalogFixtureTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        const QString path = QStringLiteral(FAIFOCODE_WORKTREE_CATALOG_FIXTURE);
        if (qEnvironmentVariableIsSet("FAIFOCODE_WRITE_WORKTREE_CATALOG_FIXTURE")) {
            QFile output(path);
            QVERIFY(output.open(QIODevice::WriteOnly));
            output.write(QJsonDocument(fixture()).toJson());
        }
        QFile input(path);
        QVERIFY2(input.open(QIODevice::ReadOnly), qPrintable(input.errorString()));
        file_ = QJsonDocument::fromJson(input.readAll()).object();
        QCOMPARE(file_.value("version").toInt(), 1);
        machines_ = machinesOf(file_);
        QCOMPARE(machines_.size(), 2);
    }

    void theCodeStillWritesThisFile() { QCOMPARE(fixture(), file_); }

    // Only from what the file says, as an app would.
    void aPairedDeviceGetsEveryExpectedResult() {
        r03::resetCredentials();
        const auto described = file_.value("device").toObject();
        for (const auto& [account, seed] : {std::pair{"signing-private-key", "signingKeySeed"},
                                            std::pair{"agreement-private-key", "agreementKeySeed"}})
            r03::credentials.insert(QStringLiteral("reader/") + account,
                                    testKey(described.value(QLatin1String(seed)).toString()));
        CredentialStore store("reader");
        QCOMPARE(CloudCrypto(&store).publicKeys().value("agreementPublicKey"),
                 described.value("agreementPublicKey"));
        QCOMPARE(CloudCrypto(&store).publicKeys().value("signingPublicKey"),
                 described.value("signingPublicKey"));
        WorktreeCatalogReader reader(&store, described.value("id").toString(),
                                     described.value("keyVersion").toInt());
        QMap<QString, int> results;
        for (const auto& value : file_.value("wrappedKeys").toArray()) {
            const auto item = value.toObject();
            const auto name = item.value("name").toString();
            const auto keysBefore = r03::credentials.size();
            const auto failed =
                reader.acceptKey(machines_.value(item.value("machineId").toString()),
                                 item.value("envelope").toObject());
            QVERIFY2(failed == item.value("failedCheck").toString(),
                     qPrintable(name + ": " + failed));
            QCOMPARE(item.value("expected").toString(), failed.isEmpty() ? "accept" : "reject");
            QCOMPARE(r03::credentials.size(), keysBefore + (failed.isEmpty() ? 1 : 0));
            ++results["key " + item.value("expected").toString()];
        }
        for (const auto& value : file_.value("worktrees").toArray()) {
            const auto item = value.toObject();
            const auto name = item.value("name").toString();
            QJsonObject names;
            const auto failed = reader.open(machines_.value(item.value("machineId").toString()),
                                            item.value("repositoryId").toString(),
                                            item.value("worktreeId").toString(),
                                            item.value("encryptedMetadata").toObject(), &names);
            QVERIFY2(failed == item.value("failedCheck").toString(),
                     qPrintable(name + ": " + failed));
            QCOMPARE(item.value("expected").toString(), failed.isEmpty() ? "accept" : "reject");
            QCOMPARE(names, item.value("names").toObject());
            ++results["names " + item.value("expected").toString()];
        }
        QCOMPARE(
            results,
            (QMap<QString, int>{
                {"key accept", 2}, {"key reject", 7}, {"names accept", 5}, {"names reject", 8}}));
    }

    void anotherPairedDeviceOpensNothingWithoutAKey() {
        r03::resetCredentials();
        CredentialStore store("stranger");
        WorktreeCatalogReader reader(&store, otherDevice.id, otherDevice.keyVersion);
        for (const auto& value : file_.value("worktrees").toArray()) {
            const auto item = value.toObject();
            QJsonObject names;
            QVERIFY(!reader
                         .open(machines_.value(item.value("machineId").toString()),
                               item.value("repositoryId").toString(),
                               item.value("worktreeId").toString(),
                               item.value("encryptedMetadata").toObject(), &names)
                         .isEmpty());
            QVERIFY(names.isEmpty());
        }
    }

    void labelsAreCutAtACharacter() {
        const auto label = [](const QString& text) {
            return QJsonDocument::fromJson(
                       worktreeMetadataPlaintext(row(repositoryId, worktreeId, text, "x")))
                .object()
                .value("repositoryLabel")
                .toString();
        };
        QCOMPARE(label(QString(512, 'a')), QString(512, 'a'));
        QCOMPARE(label(QString(513, 'a')), QString(512, 'a'));
        QCOMPARE(label(QStringLiteral("ệ").repeated(171)), QStringLiteral("ệ").repeated(170));
        const auto face = QStringLiteral("\U0001F600");
        QCOMPARE(label(face.repeated(129)), face.repeated(128));
        for (const auto& prefix : {"a", "aa", "aaa"})
            QCOMPARE(label(prefix + face.repeated(129)), prefix + face.repeated(127));
    }

    void escapedNamesStayWithinTheEnvelopeLimit() {
        const QString controls(600, QChar(1));
        const auto plaintext =
            worktreeMetadataPlaintext(row(repositoryId, worktreeId, controls, controls));
        QVERIFY2(plaintext.size() <= 3072, qPrintable(QString::number(plaintext.size())));
        QCOMPARE(QJsonDocument::fromJson(plaintext).object().value("worktreeId"), worktreeId);
    }

  private:
    QJsonObject file_;
    QHash<QString, CatalogMachine> machines_;
};

QTEST_GUILESS_MAIN(WorktreeCatalogFixtureTest)
#include "WorktreeCatalogFixtureTest.moc"
