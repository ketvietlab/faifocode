#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace faifocode::daemon {

class CredentialStore;

// The remote devices this Mac trusts, recorded on this Mac (#87). The relay's device list is a
// hint: a device receives session keys, and its commands and peer offers are accepted, only while
// its id, key version and both public keys match a pin. A pin is written when the user approves
// a pairing here, after the claim digest is recomputed from the claimed keys. Devices that were
// active when pins were introduced are adopted once from the first device list (trust on first
// use), so existing pairings keep working.
class DevicePins final {
  public:
    explicit DevicePins(CredentialStore* store);

    // base64url(SHA-256(["<ticket>","<device>",<version>,"<agreement>","<signing>"])), the
    // relay's and the phone's formula; its first characters are the code compared on both screens.
    [[nodiscard]] static QString claimDigest(const QString& ticketId, const QJsonObject& device);
    // The six characters both screens show for a claim digest, derived as the phone does; empty
    // for a digest too short to give them (#89).
    [[nodiscard]] static QString confirmationCode(const QString& claimDigest);
    // base64url(SHA-256(signing public key || agreement public key)): the host identity the
    // pairing QR code carries, so the phone can pin this Mac (#89). Empty for invalid keys.
    [[nodiscard]] static QString hostFingerprint(const QJsonObject& keys);

    // The credential account that holds the pins.
    [[nodiscard]] static QString account();
    // An empty pin set, as stored.
    [[nodiscard]] static QByteArray emptyRecord();

    // Whether a versioned pin set (including an empty one) is stored.
    [[nodiscard]] bool initialized(QString* error = nullptr) const;
    // Pins every active row once, only with explicit legacy-enrollment migration permission.
    bool adopt(const QJsonArray& devices, bool legacyEnrollment, QString* error = nullptr) const;
    // Initializes an empty pin set, replacing any earlier one: a new enrollment trusts no device.
    bool reset(QString* error = nullptr) const;
    bool pin(const QJsonObject& device, QString* error = nullptr) const;
    // Removes every key version of the device.
    bool unpin(const QString& deviceId, QString* error = nullptr) const;
    // Whether any key version of the device is pinned.
    bool pinned(const QString& deviceId, QString* error) const;
    // A device row (`id`, `keyVersion`, `keys`) that matches its pin.
    [[nodiscard]] bool trusts(const QJsonObject& device) const;
    // Keys read for a sender id and version (`/v2/device-keys`), matched against its pin.
    [[nodiscard]] bool trustsKeys(const QString& deviceId, int keyVersion,
                                  const QJsonObject& keys) const;
    // Why trustsKeys refuses these keys, for the log: the record cannot be read, this Mac
    // trusts no device, the device has no pin, or its keys are not the pinned ones.
    [[nodiscard]] QString refusal(const QString& deviceId, int keyVersion,
                                  const QJsonObject& keys) const;
    // The active rows of a device list whose keys match their pins.
    [[nodiscard]] QJsonArray trusted(const QJsonArray& devices, QString* error = nullptr) const;

  private:
    [[nodiscard]] QJsonObject read(QString* error) const;
    bool write(const QJsonObject& pins, QString* error) const;
    CredentialStore* store_{nullptr};
};

} // namespace faifocode::daemon
