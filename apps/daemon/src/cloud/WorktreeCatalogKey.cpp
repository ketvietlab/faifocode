#include "cloud/WorktreeCatalogKey.h"

#include "cloud/CloudControlBatching.h"
#include "cloud/CloudCrypto.h"
#include "cloud/CredentialStore.h"
#include "cloud/DevicePins.h"
#include "cloud/SessionCredentials.h"
#include "cloud/WorktreeCatalogSeal.h"

#include <QDateTime>
#include <QDeadlineTimer>
#include <QJsonDocument>

#include <algorithm>

namespace faifocode::daemon {
namespace {

const QString recordAccount = QStringLiteral("worktree-catalog-key");
const QString metadataField = QStringLiteral("encryptedMetadata");

QString recipientOf(const QJsonObject& device) {
    return QStringLiteral("%1/%2")
        .arg(device.value(QStringLiteral("id")).toString())
        .arg(device.value(QStringLiteral("keyVersion")).toInt());
}

QString deviceOf(const QString& recipient) { return recipient.left(recipient.lastIndexOf(u'/')); }

QString resendKey(const qint64 generation, const QString& recipient) {
    return QStringLiteral("%1/%2").arg(QString::number(generation), recipient);
}

// 0 for anything but an exact integer from 1 to `maximum`: fractions, text, and numbers JSON
// cannot carry exactly are not generations.
qint64 generationIn(const QJsonValue& value, const qint64 maximum) {
    const qint64 generation = value.isDouble() ? value.toInteger(0) : 0;
    return generation >= 1 && generation <= maximum ? generation : 0;
}

} // namespace

WorktreeCatalogKey::WorktreeCatalogKey(CredentialStore* store, Clock clock)
    : store_(store), clock_(std::move(clock)) {}

WorktreeCatalogKey::Clock WorktreeCatalogKey::systemClock() {
    return {[] { return QDateTime::currentSecsSinceEpoch(); },
            [] { return QDeadlineTimer::current().deadline(); }};
}

bool WorktreeCatalogKey::isAccount(const QString& account, const QString& machineId) {
    return account == recordAccount ||
           SessionCredentials::isKeyOf(account, worktreeCatalogId(machineId));
}

void WorktreeCatalogKey::reset() {
    offered_.reset();
    sealingPausedUntil_ = 0;
    relayGeneration_ = 0;
    relayRenewals_ = 0;
    skips_ = 0;
    retirePending_.clear();
    unanswered_ = 0;
    resendAt_.clear();
    rows_.clear();
    retryNow();
}

void WorktreeCatalogKey::retryNow() {
    deliveryRetryAt_ = 0;
    deliveryFailures_ = 0;
}

QString WorktreeCatalogKey::scopeOf(const Enrollment& enrollment) {
    return QString::fromUtf8(
        CloudCrypto::canonical({enrollment.relay, enrollment.workspaceId, enrollment.machineId,
                                enrollment.machineKeyVersion}));
}

WorktreeCatalogKey::Record WorktreeCatalogKey::read(const CredentialStore& view, QString* error) {
    const QByteArray stored = view.read(recordAccount, error);
    if (!error->isEmpty())
        return {};
    // A damaged record leaves no scope, so its key is replaced; its generation still counts when
    // it can be read, since the next one must be later.
    const QJsonObject object = QJsonDocument::fromJson(stored).object();
    Record record;
    record.scope = object.value(QStringLiteral("scope")).toString();
    record.generation = generationIn(object.value(QStringLiteral("generation")), maximumGeneration);
    record.accepted = object.value(QStringLiteral("accepted")).toBool();
    record.retired = object.value(QStringLiteral("retired")).toBool();
    const QJsonObject wraps = object.value(QStringLiteral("wraps")).toObject();
    for (auto entry = wraps.begin(); entry != wraps.end(); ++entry) {
        const QJsonObject wrap = entry.value().toObject();
        record.wraps.insert(entry.key(), {wrap.value(QStringLiteral("envelope")).toObject(),
                                          wrap.value(QStringLiteral("sent")).toBool()});
    }
    for (const QJsonValue& device : object.value(QStringLiteral("removed")).toArray())
        record.removed.insert(device.toString());
    if (record.generation == 0)
        record.scope.clear();
    return record;
}

bool WorktreeCatalogKey::write(const CredentialStore& view, const Record& record, QString* error) {
    QJsonObject wraps;
    for (auto entry = record.wraps.cbegin(); entry != record.wraps.cend(); ++entry)
        wraps.insert(entry.key(), QJsonObject{{QStringLiteral("envelope"), entry->envelope},
                                              {QStringLiteral("sent"), entry->sent}});
    QStringList removed(record.removed.cbegin(), record.removed.cend());
    removed.sort();
    return view.write(
        recordAccount,
        QJsonDocument(QJsonObject{{QStringLiteral("scope"), record.scope},
                                  {QStringLiteral("generation"), record.generation},
                                  {QStringLiteral("accepted"), record.accepted},
                                  {QStringLiteral("retired"), record.retired},
                                  {QStringLiteral("wraps"), wraps},
                                  {QStringLiteral("removed"), QJsonArray::fromStringList(removed)}})
            .toJson(QJsonDocument::Compact),
        error);
}

bool WorktreeCatalogKey::seal(const Enrollment& enrollment, QJsonArray* rows, QString* error) {
    if (!offered_.value_or(true) || clock_.steadyMilliseconds() < sealingPausedUntil_)
        return true;
    const QString scope = scopeOf(enrollment);
    QHash<QString, SealedRow> kept;
    QJsonArray result;
    const bool ready = store_->batch(
        [&](CredentialStore& view, QString* failure) {
            const Record record = read(view, failure);
            if (!failure->isEmpty())
                return false;
            CloudCrypto crypto(&view);
            const QString catalog = worktreeCatalogId(enrollment.machineId);
            // Sealing makes a missing key, which no device could then open: never seal without it.
            const bool usable = record.scope == scope && record.accepted && !record.retired &&
                                retirePending_.isEmpty() &&
                                crypto.holdsSessionKey(catalog, record.generation, failure);
            if (!failure->isEmpty())
                return false;
            for (const QJsonValue& value : std::as_const(*rows)) {
                QJsonObject row = value.toObject();
                const QString key = row.value(QStringLiteral("repositoryId")).toString() + u'\n' +
                                    row.value(QStringLiteral("worktreeId")).toString();
                const QByteArray plaintext = worktreeMetadataPlaintext(row);
                SealedRow sealed = rows_.value(key);
                const bool same = sealed.scope == scope && sealed.plaintext == plaintext &&
                                  !sealed.metadata.isEmpty();
                if (usable && (!same || sealed.generation != record.generation)) {
                    sealed = {
                        scope, record.generation, plaintext,
                        sealWorktreeMetadata(crypto,
                                             {enrollment.workspaceId, enrollment.machineId,
                                              enrollment.machineKeyVersion, record.generation},
                                             row, failure)};
                    if (sealed.metadata.isEmpty())
                        return false;
                } else if (!same) {
                    result.append(row);
                    continue;
                }
                row.insert(metadataField, sealed.metadata);
                kept.insert(key, sealed);
                result.append(row);
            }
            return true;
        },
        error);
    if (!ready)
        return false;
    rows_ = kept;
    *rows = result;
    return true;
}

bool WorktreeCatalogKey::isSealed(const QJsonArray& rows) {
    return std::any_of(rows.begin(), rows.end(), [](const QJsonValue& row) {
        return row.toObject().contains(metadataField);
    });
}

QJsonArray WorktreeCatalogKey::withoutSealed(const QJsonArray& rows) {
    QJsonArray plain;
    for (const QJsonValue& value : rows) {
        QJsonObject row = value.toObject();
        row.remove(metadataField);
        plain.append(row);
    }
    return plain;
}

void WorktreeCatalogKey::pauseSealing() {
    sealingPausedUntil_ = clock_.steadyMilliseconds() + pauseMilliseconds;
    rows_.clear();
}

bool WorktreeCatalogKey::retire(const QString& deviceId) {
    bool held = false;
    QString error;
    const bool ready = store_->batch(
        [&](CredentialStore& view, QString* failure) {
            Record record = read(view, failure);
            if (!failure->isEmpty())
                return false;
            const auto recipients = record.wraps.keys();
            held = std::any_of(recipients.begin(), recipients.end(), [&](const QString& recipient) {
                return deviceOf(recipient) == deviceId;
            });
            // Only a device this machine knows is remembered, so the record stays small whatever
            // ids are announced.
            const bool known = held || DevicePins(&view).pinned(deviceId, failure);
            if (!failure->isEmpty())
                return false;
            const bool retiring = held && !record.retired;
            if (!retiring && (!known || record.removed.contains(deviceId)))
                return true;
            record.retired = record.retired || held;
            record.removed.insert(deviceId);
            return write(view, record, failure);
        },
        &error);
    // Without the store it is unknown whether the device had the key: assume it did.
    if (!ready) {
        retirePending_.insert(deviceId);
        held = true;
    }
    return held;
}

bool WorktreeCatalogKey::admit(const QString& deviceId, QString* error) {
    const bool ready = store_->batch(
        [&](CredentialStore& view, QString* failure) {
            Record record = read(view, failure);
            if (!failure->isEmpty())
                return false;
            // A key it had is still replaced when its retirement was not recorded.
            if (retirePending_.contains(deviceId))
                record.retired = true;
            else if (!record.removed.contains(deviceId))
                return true;
            record.removed.remove(deviceId);
            return write(view, record, failure);
        },
        error);
    if (ready)
        retirePending_.remove(deviceId);
    return ready;
}

bool WorktreeCatalogKey::take(CredentialStore& view, const Enrollment& enrollment,
                              const QJsonArray& devices, const bool waiting, Delivery* delivery,
                              QString* error) {
    // Read with the key: a pin removed meanwhile must not receive it.
    const QJsonArray trusted = DevicePins(&view).trusted(devices, error);
    if (!error->isEmpty())
        return false;
    Record record = read(view, error);
    if (!error->isEmpty())
        return false;
    const qsizetype remembered = record.removed.size();
    record.removed.unite(retirePending_);
    bool changed = record.removed.size() != remembered;
    // The relay's list may still name a device after its removal.
    QJsonArray paired;
    QSet<QString> recipients;
    for (const QJsonValue& device : trusted) {
        if (record.removed.contains(device.toObject().value(QStringLiteral("id")).toString()))
            continue;
        paired.append(device);
        recipients.insert(recipientOf(device.toObject()));
    }

    CloudCrypto crypto(&view);
    const QString scope = scopeOf(enrollment);
    const QString catalog = worktreeCatalogId(enrollment.machineId);
    const auto wrapped = record.wraps.keys();
    // A device that had the key is no longer paired, or has new keys.
    const bool lost = record.retired || !retirePending_.isEmpty() ||
                      !std::all_of(wrapped.begin(), wrapped.end(), [&](const QString& recipient) {
                          return recipients.contains(recipient);
                      });
    // A wait after a failure never leaves such a device's key in use.
    if (waiting && !lost)
        return true;
    const bool renew = lost || record.scope != scope || relayGeneration_ >= record.generation ||
                       !crypto.holdsSessionKey(catalog, record.generation, error);
    if (!error->isEmpty())
        return false;
    if (recipients.isEmpty()) {
        // Nobody to make a key for; the one there is seals nothing new.
        if (record.scope == scope && renew && !record.retired)
            record.retired = changed = true;
        return !changed || write(view, record, error);
    }

    if (renew) {
        const qint64 generation = std::max(
            {qint64(1), clock_.unixSeconds(), record.generation + 1, relayGeneration_ + 1});
        if (generation > maximumGeneration) {
            *error = QStringLiteral("The worktree catalog key cannot be renewed.");
            return false;
        }
        if (!view.removeIf(
                [&](const QString& account) {
                    return SessionCredentials::isKeyOf(account, catalog);
                },
                error))
            return false;
        // `crypto` may still hold a key removed here, but never one of the new generation.
        record = {scope, generation, false, false, {}, record.removed};
        changed = true;
    }
    const qint64 now = clock_.steadyMilliseconds();
    for (const QJsonValue& value : std::as_const(paired)) {
        const QJsonObject device = value.toObject();
        const QString recipient = recipientOf(device);
        if (resendAt_.value(resendKey(record.generation, recipient)) > now ||
            delivery->recipients.contains(recipient))
            continue;
        Wrap& wrap = record.wraps[recipient];
        if (!CloudCrypto::validWrappedSessionKey(wrap.envelope)) {
            wrap.envelope =
                crypto.wrapSessionKey(catalog, record.generation, 1, device, enrollment.machineId,
                                      enrollment.machineKeyVersion, error);
            if (wrap.envelope.isEmpty())
                return false;
            changed = true;
        }
        // Recorded before it leaves: an answer that is lost may still mean the device has it.
        if (!wrap.sent) {
            wrap.sent = changed = true;
            delivery->firstSent.insert(recipient);
        }
        delivery->recipients.append(recipient);
        delivery->envelopes.append(wrap.envelope);
        if (delivery->envelopes.size() == maximumEnvelopes)
            break;
    }
    delivery->generation = record.generation;
    return !changed || write(view, record, error);
}

std::optional<WorktreeCatalogKey::Delivery>
WorktreeCatalogKey::nextDelivery(const Enrollment& enrollment, const QJsonArray& devices,
                                 QString* error) {
    if (!offered_.value_or(false) || unanswered_ != 0)
        return std::nullopt;
    const bool waiting = clock_.steadyMilliseconds() < deliveryRetryAt_;
    Delivery delivery;
    const bool ready = store_->batch(
        [&](CredentialStore& view, QString* failure) {
            return take(view, enrollment, devices, waiting, &delivery, failure);
        },
        error);
    if (!ready)
        return std::nullopt;
    retirePending_.clear();
    if (delivery.envelopes.isEmpty())
        return std::nullopt;
    delivery.id = unanswered_ = ++lastDelivery_;
    return delivery;
}

void WorktreeCatalogKey::waitAfterFailure(const bool refused) {
    deliveryRetryAt_ =
        clock_.steadyMilliseconds() + eventUploadBackoffMilliseconds(++deliveryFailures_, refused);
}

bool WorktreeCatalogKey::delivered(const Delivery& delivery, const int status,
                                   const QJsonValue& answer) {
    if (delivery.id != unanswered_)
        return false;
    unanswered_ = 0;
    const QJsonObject reply = answer.toObject();
    const QJsonValue held = reply.value(QStringLiteral("generation"));
    if (status == 404) {
        deliveryRetryAt_ = clock_.steadyMilliseconds() + pauseMilliseconds;
        return false;
    }
    if (status == 409 && reply.value(QStringLiteral("code")).toString() ==
                             QStringLiteral("worktree_key_generation_stale")) {
        // The relay's word only: a number that cannot be right renews nothing.
        const qint64 later = generationIn(held, maximumRelayGeneration);
        if (later <= delivery.generation) {
            waitAfterFailure(true);
            return false;
        }
        relayGeneration_ = later;
        if (++relayRenewals_ > maximumRelayRenewals) {
            relayRenewals_ = 0;
            deliveryRetryAt_ = clock_.steadyMilliseconds() + pauseMilliseconds;
        }
        return false;
    }
    if (status != 202) {
        waitAfterFailure(eventUploadRefused(status));
        return false;
    }

    // Only this answers whether the relay holds the key: with every device skipped it keeps the
    // generation it had.
    const bool accepted = generationIn(held, maximumGeneration) == delivery.generation;
    QSet<QString> skipped;
    for (const QJsonValue& device : reply.value(QStringLiteral("skippedDeviceIds")).toArray())
        skipped.insert(device.toString());
    bool published = false;
    QString error;
    const bool ready = store_->batch(
        [&](CredentialStore& view, QString* failure) {
            Record record = read(view, failure);
            if (!failure->isEmpty())
                return false;
            if (record.generation != delivery.generation)
                return true;
            bool changed = false;
            // A device that was skipped never got the key, so losing it later renews nothing.
            for (const QString& recipient : delivery.firstSent)
                if (skipped.contains(deviceOf(recipient)))
                    changed = record.wraps.remove(recipient) || changed;
            published = accepted && !record.accepted;
            if (published)
                record.accepted = changed = true;
            return !changed || write(view, record, failure);
        },
        &error);
    if (!ready) {
        waitAfterFailure(false);
        return false;
    }
    if (!accepted) {
        waitAfterFailure(true);
        return false;
    }
    retryNow();
    relayRenewals_ = 0;
    // A skipped device means the relay's list is behind: offer it the key again, less often
    // each time, without holding up the others.
    skips_ = skipped.isEmpty() ? 0 : skips_ + 1;
    const qint64 now = clock_.steadyMilliseconds();
    const qint64 skippedAgain = now + eventUploadBackoffMilliseconds(skips_, true);
    resendAt_.removeIf([&](const QHash<QString, qint64>::iterator entry) {
        return !entry.key().startsWith(QString::number(delivery.generation) + u'/');
    });
    for (const QString& recipient : delivery.recipients)
        resendAt_.insert(resendKey(delivery.generation, recipient),
                         skipped.contains(deviceOf(recipient)) ? skippedAgain
                                                               : now + resendMilliseconds);
    return published;
}

} // namespace faifocode::daemon
