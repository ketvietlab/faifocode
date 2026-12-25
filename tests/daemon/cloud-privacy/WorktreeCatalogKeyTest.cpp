// The worktree catalogue's key from its creation to its replacement, with paired devices that
// read what it seals and a relay that only answers what each test tells it to.
#include "cloud/WorktreeCatalogKey.h"
#include "../WorktreeCatalogReader.h"
#include "MemoryCredentials.h"
#include "cloud/CloudControlBatching.h"
#include "cloud/CredentialStore.h"
#include "cloud/DevicePins.h"
#include "cloud/SessionCredentials.h"

#include <QJsonDocument>
#include <QtTest>

#include <algorithm>
#include <limits>

using namespace faifocode::daemon;

namespace {
const QString recordAccount = QStringLiteral("worktree-catalog-key");
const QString daemonService = QStringLiteral("dev.faifocode.daemon.control/");
constexpr qint64 hour = 60 * 60 * 1000;

struct Phone {
    QString id;
    int version;
    CredentialStore store;
    QJsonObject row;

    explicit Phone(const QString& name, const int keyVersion = 1)
        : id(name), version(keyVersion),
          store(QStringLiteral("phone-%1-%2").arg(name).arg(keyVersion)),
          row{{"id", name},
              {"keyVersion", keyVersion},
              {"status", "active"},
              {"keys", CloudCrypto(&store).publicKeys()}} {}
};

QJsonObject worktree(const QString& id, const QString& label) {
    return {{"repositoryId", "repository"},
            {"repositoryLabel", "Kho mã"},
            {"worktreeId", id},
            {"worktreeLabel", label}};
}

QJsonObject metadataOf(const QJsonArray& rows, const qsizetype index) {
    return rows.at(index).toObject().value("encryptedMetadata").toObject();
}

struct Machine {
    CredentialStore store;
    qint64 seconds{1'800'000'000};
    qint64 steady{1'000'000};
    WorktreeCatalogKey key{&store, {[this] { return seconds; }, [this] { return steady; }}};
    WorktreeCatalogKey::Enrollment enrollment{"https://synthetic.invalid", "workspace", "machine",
                                              1};
    QString error;

    Machine() { key.offer(true); }

    void pin(const Phone& phone) {
        if (!DevicePins(&store).pin(phone.row))
            qFatal("Synthetic pin failed");
    }
    std::optional<WorktreeCatalogKey::Delivery> next(const QJsonArray& devices) {
        error.clear();
        return key.nextDelivery(enrollment, devices, &error);
    }
    // Sends what is due to a relay that takes it; the generation, or 0 when nothing was due.
    qint64 deliver(const QJsonArray& devices) {
        const auto delivery = next(devices);
        if (!delivery)
            return 0;
        (void)key.delivered(*delivery, 202, answer(delivery->generation));
        return delivery->generation;
    }
    static QJsonObject answer(const QJsonValue& generation, const QJsonArray& skipped = {}) {
        return {{"generation", generation}, {"skippedDeviceIds", skipped}};
    }
    static QJsonObject stale(const QJsonValue& generation) {
        return {{"code", "worktree_key_generation_stale"},
                {"message", "stale"},
                {"generation", generation}};
    }
    QJsonArray sealed(QJsonArray rows) {
        if (!key.seal(enrollment, &rows, &error))
            return {};
        return rows;
    }
    CatalogMachine described(const qint64 generation) {
        const auto keys = CloudCrypto(&store).publicKeys();
        return {enrollment.workspaceId, enrollment.machineId, enrollment.machineKeyVersion,
                CloudCrypto::fromBase64Url(keys.value("signingPublicKey").toString()), generation};
    }
    QStringList keyAccounts() const {
        QStringList accounts;
        for (const QString& account : r03::credentials.keys())
            if (account.startsWith(daemonService) &&
                SessionCredentials::isKeyOf(account.mid(daemonService.size()),
                                            worktreeCatalogId(enrollment.machineId)))
                accounts.append(account);
        return accounts;
    }
};

// The name a phone reads after taking the envelopes of a delivery, or why it reads none.
QString read(Phone& phone, const CatalogMachine& machine, const QJsonArray& envelopes,
             const QJsonObject& row) {
    WorktreeCatalogReader reader(&phone.store, phone.id, phone.version);
    QString refused = "no key";
    for (const QJsonValue& envelope : envelopes)
        if (envelope.toObject().value("recipientDeviceId").toString() == phone.id)
            refused = reader.acceptKey(machine, envelope.toObject());
    QJsonObject names;
    const QString failed = reader.open(machine, row.value("repositoryId").toString(),
                                       row.value("worktreeId").toString(),
                                       row.value("encryptedMetadata").toObject(), &names);
    return failed.isEmpty() ? names.value("worktreeLabel").toString()
                            : QStringLiteral("refused: %1, %2").arg(refused, failed);
}
} // namespace

class WorktreeCatalogKeyTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() { r03::resetCredentials(); }

    void namesAreSealedOnceTheRelayHoldsTheKey() {
        Machine machine;
        Phone phone("phone"), stranger("stranger");
        machine.pin(phone);
        const QJsonArray rows{worktree("a", "Nhánh chính")};
        QCOMPARE(machine.sealed(rows), rows);

        // The relay also lists a device this machine never paired.
        const auto delivery = machine.next({phone.row, stranger.row});
        QVERIFY2(delivery, qPrintable(machine.error));
        QCOMPARE(delivery->generation, machine.seconds);
        QCOMPARE(delivery->recipients, QStringList{"phone/1"});
        QCOMPARE(machine.sealed(rows), rows);
        QVERIFY(!machine.next({phone.row}));

        QVERIFY(machine.key.delivered(*delivery, 202, Machine::answer(delivery->generation)));
        const auto sealed = machine.sealed(rows);
        const auto described = machine.described(delivery->generation);
        QCOMPARE(read(phone, described, delivery->envelopes, sealed.at(0).toObject()),
                 QString("Nhánh chính"));
        QVERIFY(read(stranger, described, delivery->envelopes, sealed.at(0).toObject())
                    .startsWith("refused"));
        auto moved = sealed.at(0).toObject();
        moved.insert("worktreeId", "b");
        QCOMPARE(read(phone, described, delivery->envelopes, moved),
                 QString("refused: , signature"));
        // Unchanged names keep their envelope, so an unchanged heartbeat stays unchanged.
        QCOMPARE(machine.sealed(rows), sealed);
        QCOMPARE(WorktreeCatalogKey::withoutSealed(sealed), rows);
    }

    void withoutTheCapabilityOrADeviceThereIsNoKey() {
        Machine machine;
        Phone phone("phone");
        QVERIFY(!machine.next({phone.row}));
        QVERIFY(!machine.next({}));
        QVERIFY(machine.keyAccounts().isEmpty());
        machine.pin(phone);
        machine.key.offer(false);
        QVERIFY(!machine.next({phone.row}));
        QVERIFY(machine.keyAccounts().isEmpty());
        QVERIFY(!r03::credentials.contains(daemonService + recordAccount));

        // A relay that stops offering it gets plain rows; the key stays for when it does again.
        machine.key.offer(true);
        const qint64 generation = machine.deliver({phone.row});
        const QJsonArray rows{worktree("a", "A")};
        const auto sealed = machine.sealed(rows);
        QVERIFY(WorktreeCatalogKey::isSealed(sealed));
        machine.key.offer(false);
        QCOMPARE(machine.sealed(rows), rows);
        machine.key.offer(true);
        QCOMPARE(machine.sealed(rows), sealed);
        QVERIFY(!machine.next({phone.row}));
        QVERIFY(generation > 0);
    }

    void aRestartSealsTheFirstHeartbeatWithTheSameKey() {
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const auto delivery = machine.next({phone.row});
        QVERIFY(machine.key.delivered(*delivery, 202, Machine::answer(delivery->generation)));

        WorktreeCatalogKey restarted(
            &machine.store, {[&] { return machine.seconds + 60; }, [] { return qint64(1); }});
        QJsonArray rows{worktree("a", "A")};
        QVERIFY(restarted.seal(machine.enrollment, &rows, &machine.error));
        QCOMPARE(read(phone, machine.described(delivery->generation), delivery->envelopes,
                      rows.at(0).toObject()),
                 QString("A"));
        restarted.offer(true);
        const auto again = restarted.nextDelivery(machine.enrollment, {phone.row}, &machine.error);
        QVERIFY(again);
        QCOMPARE(again->generation, delivery->generation);
        QCOMPARE(again->envelopes, delivery->envelopes);
    }

    void aNewDeviceGetsTheSameKey() {
        Machine machine;
        Phone first("first"), second("second");
        machine.pin(first);
        const qint64 generation = machine.deliver({first.row});
        const auto sealed = machine.sealed({worktree("a", "A")});
        machine.pin(second);
        machine.seconds += 100;
        const auto delivery = machine.next({first.row, second.row});
        QVERIFY(delivery);
        QCOMPARE(delivery->generation, generation);
        QCOMPARE(delivery->recipients, QStringList{"second/1"});
        // The others keep reading while the new device waits for its copy.
        QCOMPARE(machine.sealed({worktree("a", "A")}), sealed);
        QCOMPARE(read(second, machine.described(generation), delivery->envelopes,
                      sealed.at(0).toObject()),
                 QString("A"));
    }

    void aDeviceThatLosesItsPairingNeverGetsTheNextKey_data() {
        QTest::addColumn<QString>("how");
        QTest::newRow("revoked-here") << "revoked";
        QTest::newRow("gone-from-the-list") << "gone";
        QTest::newRow("inactive-in-the-list") << "inactive";
        QTest::newRow("unpinned") << "unpinned";
        QTest::newRow("new-key-version") << "rekeyed";
    }
    void aDeviceThatLosesItsPairingNeverGetsTheNextKey() {
        QFETCH(QString, how);
        Machine machine;
        Phone kept("kept"), lost("lost"), rekeyed("lost", 2);
        machine.pin(kept);
        machine.pin(lost);
        const auto first = machine.next({kept.row, lost.row});
        QVERIFY(machine.key.delivered(*first, 202, Machine::answer(first->generation)));
        const auto before = machine.sealed({worktree("a", "A"), worktree("b", "B")});

        QJsonArray devices{kept.row, lost.row};
        if (how == "revoked") {
            QVERIFY(!machine.key.retire("never-paired"));
            QVERIFY(machine.key.retire("lost"));
            devices = {kept.row};
        } else if (how == "gone") {
            devices = {kept.row};
        } else if (how == "inactive") {
            auto row = lost.row;
            row.insert("status", "revoked");
            devices = {kept.row, row};
        } else if (how == "unpinned") {
            QVERIFY(DevicePins(&machine.store).unpin("lost"));
        } else {
            QVERIFY(DevicePins(&machine.store).unpin("lost"));
            machine.pin(rekeyed);
            devices = {kept.row, rekeyed.row};
        }
        if (how == "revoked")
            // From the moment it is known, before any new key.
            QVERIFY(!machine.sealed({worktree("a", "new")})
                         .at(0)
                         .toObject()
                         .contains("encryptedMetadata"));

        const auto second = machine.next(devices);
        QVERIFY2(second, qPrintable(machine.error));
        QVERIFY(second->generation > first->generation);
        QCOMPARE(second->recipients.contains("lost/1"), false);
        QCOMPARE(second->recipients.size(), how == "rekeyed" ? 2 : 1);
        QCOMPARE(machine.keyAccounts().size(), 1);

        QVERIFY(machine.key.delivered(*second, 202, Machine::answer(second->generation)));
        const auto after = machine.sealed({worktree("a", "A"), worktree("b", "B")});
        QVERIFY(metadataOf(after, 0) != metadataOf(before, 0));
        const auto described = machine.described(second->generation);
        QCOMPARE(read(kept, described, second->envelopes, after.at(0).toObject()), QString("A"));
        // It still has the first key, and that opens nothing of the second.
        QCOMPARE(read(lost, machine.described(first->generation), first->envelopes,
                      before.at(0).toObject()),
                 QString("A"));
        QVERIFY(
            read(lost, described, second->envelopes, after.at(0).toObject()).startsWith("refused"));
        if (how == "rekeyed")
            QCOMPARE(read(rekeyed, described, second->envelopes, after.at(0).toObject()),
                     QString("A"));
    }

    void whileANewKeyWaitsOnlyUnchangedNamesStaySealed() {
        Machine machine;
        Phone kept("kept"), lost("lost");
        machine.pin(kept);
        machine.pin(lost);
        machine.deliver({kept.row, lost.row});
        const auto before = machine.sealed({worktree("a", "A"), worktree("b", "B")});
        const auto delivery = machine.next({kept.row});
        QVERIFY(delivery);
        QVERIFY(!machine.key.delivered(*delivery, 503, {}));

        const auto waiting =
            machine.sealed({worktree("a", "A"), worktree("b", "renamed"), worktree("c", "C")});
        QCOMPARE(waiting.size(), 3);
        QCOMPARE(metadataOf(waiting, 0), metadataOf(before, 0));
        QCOMPARE(waiting.at(1).toObject(), worktree("b", "renamed"));
        QCOMPARE(waiting.at(2).toObject(), worktree("c", "C"));

        machine.steady += 60'000;
        QCOMPARE(machine.deliver({kept.row}), delivery->generation);
        const auto after = machine.sealed({worktree("a", "A"), worktree("b", "renamed")});
        QVERIFY(!metadataOf(after, 0).isEmpty() && !metadataOf(after, 1).isEmpty());
        QVERIFY(metadataOf(after, 0) != metadataOf(before, 0));
    }

    void anUnreadableStoreOrPinIsNotALostDevice() {
        Machine machine;
        Phone phone("phone"), second("second");
        machine.pin(phone);
        machine.pin(second);
        const qint64 generation = machine.deliver({phone.row, second.row});
        machine.steady += 2 * hour;
        const auto stored = r03::credentials;
        for (const QString& account :
             {recordAccount, DevicePins::account(),
              machine.keyAccounts().constFirst().mid(daemonService.size())}) {
            r03::failReadsOf = account;
            QVERIFY(!machine.next({phone.row, second.row}));
            QVERIFY(!machine.error.isEmpty());
            r03::failReadsOf.clear();
            QCOMPARE(r03::credentials, stored);
        }
        // Nor is a heartbeat sent as if there were nothing to seal.
        r03::failReadsOf = recordAccount;
        QJsonArray rows{worktree("a", "A")};
        machine.error.clear();
        QVERIFY(!machine.key.seal(machine.enrollment, &rows, &machine.error));
        QVERIFY(!machine.error.isEmpty());
        r03::failReadsOf.clear();
        QCOMPARE(machine.deliver({phone.row, second.row}), generation);
    }

    void aRetirementTheStoreRefusedStillEndsTheKey() {
        Machine machine;
        Phone kept("kept"), lost("lost");
        machine.pin(kept);
        machine.pin(lost);
        const qint64 generation = machine.deliver({kept.row, lost.row});
        r03::failWrites = true;
        QVERIFY(machine.key.retire("lost"));
        r03::failWrites = false;
        const QJsonArray rows{worktree("a", "A")};
        QCOMPARE(machine.sealed(rows), rows);
        // The relay's list may still name it; the key is new and not for it.
        const auto next = machine.next({kept.row, lost.row});
        QVERIFY(next && next->generation > generation);
        QCOMPARE(next->recipients, QStringList{"kept/1"});
    }

    void aRemovedDeviceTheRelayStillListsGetsNoKeyUntilPairedAgain() {
        Machine machine;
        Phone kept("kept"), lost("lost"), early("early");
        machine.pin(kept);
        machine.pin(lost);
        machine.pin(early);
        // Removed before there is any key, and one removed after it had the key.
        QVERIFY(!machine.key.retire("early"));
        const QJsonArray devices{kept.row, lost.row, early.row};
        const auto first = machine.next(devices);
        QVERIFY(first);
        QCOMPARE(first->recipients, (QStringList{"kept/1", "lost/1"}));
        QVERIFY(machine.key.delivered(*first, 202, Machine::answer(first->generation)));
        QVERIFY(machine.key.retire("lost"));

        const auto second = machine.next(devices);
        QVERIFY(second && second->generation > first->generation);
        QCOMPARE(second->recipients, QStringList{"kept/1"});
        QVERIFY(machine.key.delivered(*second, 202, Machine::answer(second->generation)));

        // A restart and a later key remember it.
        WorktreeCatalogKey restarted{
            &machine.store, {[&] { return machine.seconds; }, [&] { return machine.steady; }}};
        restarted.offer(true);
        QVERIFY(restarted.retire("kept"));
        QVERIFY(restarted.admit("kept", &machine.error));
        const auto third = restarted.nextDelivery(machine.enrollment, devices, &machine.error);
        QVERIFY(third);
        QCOMPARE(third->recipients, QStringList{"kept/1"});
        QVERIFY(restarted.delivered(*third, 202, Machine::answer(third->generation)));

        // Paired again, it gets the key in use.
        QVERIFY(restarted.admit("lost", &machine.error));
        const auto again = restarted.nextDelivery(machine.enrollment, devices, &machine.error);
        QVERIFY(again);
        QCOMPARE(again->generation, third->generation);
        QCOMPARE(again->recipients, QStringList{"lost/1"});
    }

    void aLostOrDamagedKeyIsReplacedByALaterOne_data() {
        QTest::addColumn<QString>("damage");
        QTest::newRow("key-gone") << "key";
        QTest::newRow("record-gone") << "record";
        QTest::newRow("record-cut") << "cut";
        QTest::newRow("scope-gone") << "scope";
    }
    void aLostOrDamagedKeyIsReplacedByALaterOne() {
        QFETCH(QString, damage);
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const qint64 generation = machine.deliver({phone.row});
        const QString record = daemonService + recordAccount;
        if (damage == "key") {
            r03::credentials.remove(machine.keyAccounts().constFirst());
            machine.seconds -= 1000;
        } else if (damage == "scope") {
            auto object = QJsonDocument::fromJson(r03::credentials.value(record)).object();
            object.remove("scope");
            r03::credentials.insert(record, QJsonDocument(object).toJson());
            machine.seconds -= 1000;
        } else {
            // Without the old number only the clock can give a later one.
            if (damage == "record")
                r03::credentials.remove(record);
            else
                r03::credentials.insert(record, r03::credentials.value(record).chopped(5));
            machine.seconds += 1;
        }
        const QJsonArray rows{worktree("a", "A")};
        // No device could open what a silently remade key seals.
        QCOMPARE(machine.sealed(rows), rows);
        QVERIFY(machine.keyAccounts().size() == (damage == "key" ? 0 : 1));
        machine.steady += 2 * hour;
        QVERIFY(machine.deliver({phone.row}) > generation);
        QCOMPARE(machine.keyAccounts().size(), 1);
        QVERIFY(WorktreeCatalogKey::isSealed(machine.sealed(rows)));
    }

    void everyNewKeyHasALaterGeneration() {
        Machine machine;
        Phone kept("kept"), lost("lost");
        machine.pin(kept);
        machine.pin(lost);
        qint64 last = 0;
        // Within one second, then with the clock set back a day.
        for (const qint64 change : {0, 0, -86'400}) {
            machine.seconds += change;
            const qint64 generation = machine.deliver({kept.row, lost.row});
            QVERIFY(generation > last);
            last = generation;
            QVERIFY(machine.key.retire("lost"));
            QVERIFY(machine.key.admit("lost", &machine.error));
        }
    }

    void anotherEnrollmentGetsAnotherKey_data() {
        QTest::addColumn<QString>("changed");
        for (const char* field : {"relay", "workspace", "machine", "version"})
            QTest::newRow(field) << field;
    }
    void anotherEnrollmentGetsAnotherKey() {
        QFETCH(QString, changed);
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const qint64 generation = machine.deliver({phone.row});
        const QJsonArray rows{worktree("a", "A")};
        QVERIFY(WorktreeCatalogKey::isSealed(machine.sealed(rows)));
        if (changed == "relay")
            machine.enrollment.relay = "https://other.invalid";
        else if (changed == "workspace")
            machine.enrollment.workspaceId = "other";
        else if (changed == "machine")
            machine.enrollment.machineId = "other";
        else
            machine.enrollment.machineKeyVersion = 2;
        QCOMPARE(machine.sealed(rows), rows);
        QVERIFY(machine.deliver({phone.row}) > generation);
        QVERIFY(WorktreeCatalogKey::isSealed(machine.sealed(rows)));
    }

    void aLaterGenerationAtTheRelayIsPassed() {
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const auto first = machine.next({phone.row});
        const qint64 held = first->generation + 5000;
        QVERIFY(!machine.key.delivered(*first, 409, Machine::stale(held)));
        const auto second = machine.next({phone.row});
        QVERIFY(second);
        QCOMPARE(second->generation, held + 1);
        QVERIFY(machine.key.delivered(*second, 202, Machine::answer(held + 1)));
    }

    void aGenerationThatCannotBeRightRenewsNothing_data() {
        QTest::addColumn<QJsonValue>("reported");
        QTest::newRow("missing") << QJsonValue(QJsonValue::Undefined);
        QTest::newRow("null") << QJsonValue();
        QTest::newRow("text") << QJsonValue("1900000000");
        QTest::newRow("fraction") << QJsonValue(1900000000.5);
        QTest::newRow("zero") << QJsonValue(0);
        QTest::newRow("negative") << QJsonValue(-1900000000);
        QTest::newRow("earlier") << QJsonValue(1700000000);
        QTest::newRow("the-same") << QJsonValue(1800000000);
        QTest::newRow("largest-exact") << QJsonValue(WorktreeCatalogKey::maximumGeneration);
        QTest::newRow("beyond-exact") << QJsonValue(9007199254740993LL);
        QTest::newRow("largest-integer") << QJsonValue(std::numeric_limits<qint64>::max());
        QTest::newRow("beyond-integer") << QJsonValue(1e300);
    }
    void aGenerationThatCannotBeRightRenewsNothing() {
        QFETCH(QJsonValue, reported);
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const auto first = machine.next({phone.row});
        QCOMPARE(first->generation, 1'800'000'000);
        QVERIFY(!machine.key.delivered(*first, 409, Machine::stale(reported)));
        machine.steady += hour;
        const auto second = machine.next({phone.row});
        QVERIFY(second);
        QCOMPARE(second->generation, first->generation);
        QCOMPARE(second->envelopes, first->envelopes);
    }

    void aRelayCannotKeepAskingForNewKeys() {
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const auto renewals = [&] {
            int made = 0;
            qint64 last = 0;
            for (int i = 0; i < 50; ++i) {
                const auto delivery = machine.next({phone.row});
                if (!delivery)
                    break;
                made += delivery->generation != last;
                last = delivery->generation;
                (void)machine.key.delivered(*delivery, 409,
                                            Machine::stale(delivery->generation + 5000));
            }
            return made;
        };
        QCOMPARE(renewals(), WorktreeCatalogKey::maximumRelayRenewals + 1);
        machine.steady += hour - 1;
        QVERIFY(!machine.next({phone.row}));
        machine.steady += 1;
        const auto delivery = machine.next({phone.row});
        QVERIFY(delivery);
        QVERIFY(machine.key.delivered(*delivery, 202, Machine::answer(delivery->generation)));
    }

    void theLargestReportedGenerationLeavesRoomForMore() {
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const auto first = machine.next({phone.row});
        QVERIFY(!machine.key.delivered(*first, 409,
                                       Machine::stale(WorktreeCatalogKey::maximumRelayGeneration)));
        const qint64 generation = machine.deliver({phone.row});
        QCOMPARE(generation, WorktreeCatalogKey::maximumRelayGeneration + 1);
        QVERIFY(machine.key.retire("phone"));
        QVERIFY(machine.key.admit("phone", &machine.error));
        QCOMPARE(machine.deliver({phone.row}), generation + 1);
    }

    void aRelayWithoutTheRouteIsAskedAgainAnHourLater() {
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const auto first = machine.next({phone.row});
        QVERIFY(!machine.key.delivered(*first, 404, {}));
        const QJsonArray rows{worktree("a", "A")};
        QCOMPARE(machine.sealed(rows), rows);
        machine.steady += hour - 1;
        QVERIFY(!machine.next({phone.row}));
        // The wall clock says nothing about how long it waited.
        machine.seconds += 10 * 3600;
        QVERIFY(!machine.next({phone.row}));
        machine.steady += 1;
        const auto second = machine.next({phone.row});
        QVERIFY(second);
        QCOMPARE(second->envelopes, first->envelopes);
        QVERIFY(!machine.key.delivered(*second, 404, {}));
        // Signing in may be to an upgraded relay.
        machine.key.reset();
        machine.key.offer(true);
        QVERIFY(machine.next({phone.row}));
    }

    void refusedNamesAreTriedAgainAnHourLater() {
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        machine.deliver({phone.row});
        const QJsonArray rows{worktree("a", "A")};
        QVERIFY(WorktreeCatalogKey::isSealed(machine.sealed(rows)));
        machine.key.pauseSealing();
        QCOMPARE(machine.sealed(rows), rows);
        machine.steady += hour - 1;
        QCOMPARE(machine.sealed(rows), rows);
        machine.steady += 1;
        QVERIFY(WorktreeCatalogKey::isSealed(machine.sealed(rows)));
        machine.key.pauseSealing();
        machine.key.reset();
        QVERIFY(WorktreeCatalogKey::isSealed(machine.sealed(rows)));
    }

    void failedDeliveriesKeepTheKeyAndWait_data() {
        QTest::addColumn<int>("status");
        for (const int status : {0, 400, 401, 403, 422, 429, 500, 503})
            QTest::addRow("%d", status) << status;
    }
    void failedDeliveriesKeepTheKeyAndWait() {
        QFETCH(int, status);
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const auto first = machine.next({phone.row});
        QVERIFY(!machine.key.delivered(*first, status, {}));
        QVERIFY(!machine.next({phone.row}));
        machine.steady += 1000;
        const auto second = machine.next({phone.row});
        QVERIFY(second);
        QCOMPARE(second->envelopes, first->envelopes);
        QVERIFY(!machine.key.delivered(*second, status, {}));
        for (int i = 0; i < 20; ++i) {
            machine.steady += hour;
            if (const auto again = machine.next({phone.row}))
                (void)machine.key.delivered(*again, status, {});
        }
        QVERIFY(!machine.next({phone.row}));
        // A device paired meanwhile does not wait for that.
        machine.key.retryNow();
        QCOMPARE(machine.deliver({phone.row}), first->generation);
    }

    void onlyTheSameGenerationMeansTheKeyWasTaken_data() {
        QTest::addColumn<QJsonValue>("held");
        QTest::newRow("none") << QJsonValue();
        QTest::newRow("missing") << QJsonValue(QJsonValue::Undefined);
        QTest::newRow("another") << QJsonValue(1799999999);
        QTest::newRow("text") << QJsonValue("1800000000");
    }
    void onlyTheSameGenerationMeansTheKeyWasTaken() {
        QFETCH(QJsonValue, held);
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const auto first = machine.next({phone.row});
        QVERIFY(!machine.key.delivered(*first, 202, Machine::answer(held, {"phone"})));
        const QJsonArray rows{worktree("a", "A")};
        QCOMPARE(machine.sealed(rows), rows);
        machine.steady += 1000;
        QCOMPARE(machine.deliver({phone.row}), first->generation);
        QVERIFY(WorktreeCatalogKey::isSealed(machine.sealed(rows)));
    }

    void aWaitDoesNotKeepALostDevicesKeyInUse() {
        Machine machine;
        Phone kept("kept"), lost("lost"), added("added");
        machine.pin(kept);
        machine.pin(lost);
        const qint64 generation = machine.deliver({kept.row, lost.row});
        machine.pin(added);
        const auto failed = machine.next({kept.row, lost.row, added.row});
        QVERIFY(!machine.key.delivered(*failed, 404, {}));
        QVERIFY(!machine.next({kept.row, lost.row, added.row}));
        // Removed from another device: only the relay's list says so.
        const auto renewed = machine.next({kept.row, added.row});
        QVERIFY(renewed);
        QVERIFY(renewed->generation > generation);
        QVERIFY(!machine.key.delivered(*renewed, 503, {}));
        // Once: the new key waits like any other.
        QVERIFY(!machine.next({kept.row, added.row}));
    }

    void aSkippedDeviceNeverHadTheKey() {
        Machine machine;
        Phone kept("kept"), skipped("skipped");
        machine.pin(kept);
        machine.pin(skipped);
        const auto first = machine.next({kept.row, skipped.row});
        QCOMPARE(first->recipients.size(), 2);
        QVERIFY(
            machine.key.delivered(*first, 202, Machine::answer(first->generation, {"skipped"})));
        // Still listed: tried again, with the same key.
        machine.steady += 1000;
        const auto second = machine.next({kept.row, skipped.row});
        QVERIFY(second);
        QCOMPARE(second->generation, first->generation);
        QCOMPARE(second->recipients, QStringList{"skipped/1"});
        (void)machine.key.delivered(*second, 202, Machine::answer(second->generation, {"skipped"}));
        // Gone: no reason for a new key.
        machine.steady += 2 * hour;
        QCOMPARE(machine.deliver({kept.row}), first->generation);
    }

    void aDeviceWhoseAnswerWasLostMayHaveTheKey() {
        Machine machine;
        Phone kept("kept"), lost("lost");
        machine.pin(kept);
        machine.pin(lost);
        const auto first = machine.next({kept.row, lost.row});
        QVERIFY(!machine.key.delivered(*first, 0, {}));
        machine.steady += 1000;
        const auto second = machine.next({kept.row, lost.row});
        QVERIFY(machine.key.delivered(*second, 202, Machine::answer(second->generation, {"lost"})));
        machine.steady += 1000;
        QVERIFY(machine.deliver({kept.row}) > first->generation);
    }

    void aDeliveredKeyIsSentAgainAfterTheInterval() {
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const auto first = machine.next({phone.row});
        QVERIFY(machine.key.delivered(*first, 202, Machine::answer(first->generation)));
        const int rewrites = r03::rewrites;
        machine.steady += WorktreeCatalogKey::resendMilliseconds - 1;
        QVERIFY(!machine.next({phone.row}));
        machine.steady += 1;
        const auto again = machine.next({phone.row});
        QVERIFY(again);
        QCOMPARE(again->envelopes, first->envelopes);
        QVERIFY(!machine.key.delivered(*again, 202, Machine::answer(again->generation)));
        // Every write replaces the whole OS record.
        QCOMPARE(r03::rewrites, rewrites);
    }

    void anAnswerToAnEarlierEnrollmentChangesNothing() {
        Machine machine;
        Phone phone("phone");
        machine.pin(phone);
        const auto first = machine.next({phone.row});
        machine.key.reset();
        machine.key.offer(true);
        QVERIFY(!machine.key.delivered(*first, 202, Machine::answer(first->generation)));
        const QJsonArray rows{worktree("a", "A")};
        QCOMPARE(machine.sealed(rows), rows);
    }

    void aRequestCarriesAtMostFiveHundredKeys() {
        Machine machine;
        QJsonArray devices;
        const auto keys = Phone("phone").row.value("keys").toObject();
        for (int i = 0; i < 501; ++i) {
            const QJsonObject row{{"id", QStringLiteral("device-%1").arg(i)},
                                  {"keyVersion", 1},
                                  {"status", "active"},
                                  {"keys", keys}};
            QVERIFY(DevicePins(&machine.store).pin(row));
            devices.append(row);
        }
        const auto first = machine.next(devices);
        QCOMPARE(first->envelopes.size(), 500);
        QVERIFY(machine.key.delivered(*first, 202, Machine::answer(first->generation)));
        const auto rest = machine.next(devices);
        QCOMPARE(rest->envelopes.size(), 1);
        QCOMPARE(rest->generation, first->generation);
        QVERIFY(!machine.key.delivered(*rest, 202, Machine::answer(rest->generation)));
        QVERIFY(!machine.next(devices));
    }

    void heartbeatBatchesStayWithinTheRequestLimit() {
        const auto sessions = [](const int count, const int bytes) {
            QJsonArray rows;
            for (int i = 0; i < count; ++i)
                rows.append(QJsonObject{{"id", i}, {"data", QString(bytes, u'x')}});
            return rows;
        };
        const auto size = [](const QJsonArray& rows) {
            return QJsonDocument(rows).toJson(QJsonDocument::Compact).size();
        };
        const auto catalog = sessions(100, 3300);
        const QList<QJsonArray> small{sessions(100, 100), sessions(7, 100)};
        QCOMPARE(heartbeatBatchesWithinLimit(small, catalog), small);
        QCOMPARE(heartbeatBatchesWithinLimit({QJsonArray{}}, catalog),
                 QList<QJsonArray>{QJsonArray{}});

        const QList<QJsonArray> large{sessions(100, 9000), sessions(1, 900'000)};
        const auto split = heartbeatBatchesWithinLimit(large, catalog);
        QVERIFY(split.size() > large.size());
        QJsonArray together;
        for (const auto& batch : split) {
            QVERIFY(!batch.isEmpty());
            QVERIFY(batch.size() == 1 || size(batch) + size(catalog) <= maximumHeartbeatBytes);
            for (const auto& session : batch)
                together.append(session);
        }
        QJsonArray expected = large.at(0);
        expected.append(large.at(1).at(0));
        QCOMPARE(together, expected);
    }
};

QTEST_GUILESS_MAIN(WorktreeCatalogKeyTest)
#include "WorktreeCatalogKeyTest.moc"
