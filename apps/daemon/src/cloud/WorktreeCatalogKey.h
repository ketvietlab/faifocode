#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>
#include <utility>

namespace faifocode::daemon {

class CredentialStore;

// The key that seals the names in this machine's worktree catalogue, from its creation to its
// replacement (docs/decisions/2026-12-24-sealed-worktree-names.md). It is wrapped to each paired
// device like a session key and sent on its own route; rows are sealed with it only once the relay
// holds it. A device that loses its pairing never receives the next key, even while the relay's
// list still names it, until it is paired again.
//
// It decides and stores; CloudControlClient makes the requests and reports their answers here.
class WorktreeCatalogKey final {
  public:
    struct Clock {
        std::function<qint64()> unixSeconds;
        // For waits: a changed wall clock neither ends nor extends them.
        std::function<qint64()> steadyMilliseconds;
    };
    // What a key belongs to. Any other enrollment gets a new one.
    struct Enrollment {
        QString relay;
        QString workspaceId;
        QString machineId;
        int machineKeyVersion{1};
    };
    struct Delivery {
        quint64 id{0};
        qint64 generation{0};
        QJsonArray envelopes;
        // "device/key version" of each envelope, and of those never sent before.
        QStringList recipients;
        QSet<QString> firstSent;
    };

    // A relay without the route, or that refused the sealed names, may be upgraded while this
    // daemon runs.
    static constexpr qint64 pauseMilliseconds = 60 * 60 * 1000;
    // A relay that lost a key it accepted gets it again within this interval.
    static constexpr qint64 resendMilliseconds = 60 * 60 * 1000;
    static constexpr qsizetype maximumEnvelopes = 500;
    // Generations travel as JSON numbers, exact up to this one.
    static constexpr qint64 maximumGeneration = (qint64(1) << 53) - 1;
    // Above any time in seconds, yet far enough from the limit that a relay reporting it cannot
    // use up the generations of this machine.
    static constexpr qint64 maximumRelayGeneration = qint64(1) << 52;
    // New keys in a row because the relay reported a later generation, before a pause.
    static constexpr int maximumRelayRenewals = 3;

    explicit WorktreeCatalogKey(CredentialStore* store, Clock clock = systemClock());
    [[nodiscard]] static Clock systemClock();
    void setClock(Clock clock) { clock_ = std::move(clock); }

    // The accounts to remove from the credential store when `machineId` signs out.
    [[nodiscard]] static bool isAccount(const QString& account, const QString& machineId);
    // Another enrollment, or none: forgets every wait and everything sealed.
    void reset();
    // Whether the relay's last answer lists worktrees.sealed/1.
    void offer(bool offered) { offered_ = offered; }

    // Adds `encryptedMetadata` to each row it may. A row keeps its earlier envelope, byte for
    // byte, while its names and key stay the same; while a new key waits for the relay, changed
    // rows go without one. False when the credential store cannot be read.
    [[nodiscard]] bool seal(const Enrollment& enrollment, QJsonArray* rows, QString* error);
    [[nodiscard]] static bool isSealed(const QJsonArray& rows);
    [[nodiscard]] static QJsonArray withoutSealed(const QJsonArray& rows);
    // The relay refused a heartbeat for its sealed names.
    void pauseSealing();
    // True while names are not sealed because the relay refused them.
    [[nodiscard]] bool paused() const { return clock_.steadyMilliseconds() < sealingPausedUntil_; }

    // A device lost its pairing: no later key goes to it. True when it had this key, which then
    // seals nothing new.
    [[nodiscard]] bool retire(const QString& deviceId);
    // The device was paired again. False when the credential store did not take it.
    [[nodiscard]] bool admit(const QString& deviceId, QString* error);
    // Ends the wait after a failed delivery: a device was paired.
    void retryNow();
    // The key for the devices in `devices` that this machine trusts and that lack it, making a
    // new one when needed. Nothing while a delivery is unanswered, nor in the wait after a failed
    // one unless a device lost its pairing.
    [[nodiscard]] std::optional<Delivery> nextDelivery(const Enrollment& enrollment,
                                                       const QJsonArray& devices, QString* error);
    // The answer to a delivery; status 0 when none came. True when the relay now holds a new key,
    // so the names can be sealed with it at once.
    [[nodiscard]] bool delivered(const Delivery& delivery, int status, const QJsonValue& answer);

  private:
    struct Wrap {
        QJsonObject envelope;
        bool sent{false};
    };
    struct Record {
        QString scope;
        qint64 generation{0};
        bool accepted{false};
        bool retired{false};
        QHash<QString, Wrap> wraps;
        // Devices retired and not paired again. Kept from one key to the next.
        QSet<QString> removed;
    };
    struct SealedRow {
        QString scope;
        qint64 generation{0};
        QByteArray plaintext;
        QJsonObject metadata;
    };

    [[nodiscard]] static QString scopeOf(const Enrollment& enrollment);
    [[nodiscard]] static Record read(const CredentialStore& view, QString* error);
    [[nodiscard]] static bool write(const CredentialStore& view, const Record& record,
                                    QString* error);
    [[nodiscard]] bool take(CredentialStore& view, const Enrollment& enrollment,
                            const QJsonArray& devices, bool waiting, Delivery* delivery,
                            QString* error);
    void waitAfterFailure(bool refused);

    CredentialStore* store_{nullptr};
    Clock clock_;
    // Unknown until the first answer after a start: a key the relay accepted before seals on.
    std::optional<bool> offered_;
    qint64 sealingPausedUntil_{0};
    qint64 deliveryRetryAt_{0};
    int deliveryFailures_{0};
    // Accepted deliveries in a row that skipped a device.
    int skips_{0};
    // The latest generation the relay said it holds, and the keys made because of it.
    qint64 relayGeneration_{0};
    int relayRenewals_{0};
    // Retirements the store did not take.
    QSet<QString> retirePending_;
    quint64 lastDelivery_{0};
    quint64 unanswered_{0};
    // "generation/device/key version" -> when to send it again.
    QHash<QString, qint64> resendAt_;
    QHash<QString, SealedRow> rows_;
};

} // namespace faifocode::daemon
