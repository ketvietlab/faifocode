#pragma once
#include "cloud/CloudCrypto.h"
#include <QHash>
#include <QJsonArray>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <functional>
#include <memory>
#include <optional>

namespace faifocode::daemon {
class BrowserSignIn;
}
namespace faifocode::remote {
class EventCursorStore;
class FrameSocket;
class RelayFrameLink;
} // namespace faifocode::remote

namespace faifocode::remote {
// Qt backend for a paired Desktop acting as a remote client. It never resolves host paths,
// starts a local daemon, or hands credentials/transcript contents to the Desktop UI implicitly.
class ControlV2Client final : public QObject {
    Q_OBJECT
  public:
    using Callback = std::function<void(const QJsonValue&, const QString&)>;
    explicit ControlV2Client(QUrl origin, QObject* parent = nullptr);
    ~ControlV2Client() override;
    [[nodiscard]] QJsonObject identity(QString* error = nullptr);
    // The browser-auth adapter uses identity().installationId to obtain this UserSession.
    // Account replacement fences outstanding requests and drops the previous pairing.
    bool setCredential(const QJsonObject& credential, QString* error = nullptr);
    [[nodiscard]] bool signedIn() const { return !credential_.isEmpty(); }
    // The relay subject this client is signed in as; empty when signed out.
    [[nodiscard]] QString subjectId() const {
        return credential_.value("subject").toObject().value("id").toString();
    }
    // The account entitlements the relay named in the signed-in session ("entitlements"), or
    // nullopt when it named none (signed out, or a relay that does not send them yet).
    [[nodiscard]] std::optional<QStringList> entitlements() const;
    // Rotates the session now, so entitlements() names what the account holds today rather than
    // what it held at the last rotation. The client does this by itself once when the relay
    // refuses a request with entitlement_required.
    void refreshEntitlements();
    // Commands for a machine that ended with the account's Relay access while its outbox file
    // could not record it (RelayMachineBackend). Nothing when the store could not be read, which
    // must not be taken for none.
    [[nodiscard]] std::optional<QStringList> endedCommands(const QString& machineId) const;
    bool storeEndedCommands(const QString& machineId, const QStringList& ids,
                            QString* error = nullptr);
    // Returns the relay-owned authorization URL; the UI opens it in the system browser.
    void startSignIn(Callback done);
    void cancelSignIn();
    void signOut(Callback done);
    // host is what the pairing QR code names: {machineId, keyVersion, fingerprint}. The host's
    // keys are pinned to it when the pairing is accepted (#88).
    void claimPairing(const QString& ticketId, const QString& secret, const QString& displayName,
                      const QJsonObject& host, Callback done);
    void pairingStatus(const QString& ticketId, Callback done);
    void cancelPairing();
    bool acceptPairing(const QJsonObject& approvedTicket, QString* error = nullptr);
    // The host key fingerprint pinned for the Relay's `machineId` when this client paired with
    // it (#88), for its newest key version; empty when none is. ADR 0119 names the machine by it.
    [[nodiscard]] QString pinnedFingerprint(const QString& machineId) const;
    void listSessions(Callback done);
    void listMachines(Callback done);
    void listWorktrees(Callback done);
    void events(const QJsonObject& session, qint64 afterCursor, Callback done);
    // The key a session's events are verified with, fetched once per session. A forwarded event
    // (one that did not come from events()) is then opened with openEvent(), which authenticates
    // and decrypts it the way events() does, and returns it with `payload` in place of `content`;
    // an empty object and `error` when it fails.
    void eventKeys(const QJsonObject& session,
                   std::function<void(const QByteArray&, const QString&)> done);
    [[nodiscard]] QJsonObject openEvent(const QJsonObject& session, const QByteArray& signing,
                                        QJsonObject event, QString* error = nullptr);
    // A current access token, refreshed when needed, for a connection that is not a request.
    void connectionToken(std::function<void(const QString&, const QString&)> done) {
        accessToken(std::move(done));
    }
    [[nodiscard]] QUrl origin() const { return origin_; }
    // Tells the relay which transport capabilities this device supports (when it pairs, and
    // when the set changes). The set last accepted is remembered; syncCapabilities() sends
    // again only when it differs.
    void updateCapabilities(const QStringList& capabilities, Callback done);
    void syncCapabilities(const QStringList& capabilities, Callback done);
    // What a Desktop supports: forwarded event frames on the relay path. It has no peer
    // connection, so it never lists transport.webrtc/1.
    [[nodiscard]] static QStringList desktopCapabilities();
    // The device's one socket to the relay, which carries event frames of every machine of this
    // account, created on first use and stopped when the credential is revoked. The caller
    // starts it.
    [[nodiscard]] RelayFrameLink* frameLink();
    // The durable event cursors of this account's conversations (encrypted credential store).
    [[nodiscard]] EventCursorStore* eventCursors();
    // Replaces the socket the frame link opens, before frameLink() is first used (tests).
    void setFrameSocketFactory(std::function<FrameSocket*(QObject*)> factory);
    void setFrameLinkBackoff(int initialMilliseconds, int maximumMilliseconds);
    // The paired hosts' repositories/worktrees and conversations, as
    // {repositories, conversations, rejected}. Conversation title, state, updated time and
    // branch come from the host-signed session metadata; a row whose metadata, host pin or
    // index entry fails authentication is left out and named in `rejected`, never shown.
    void projection(Callback done);
    // The same with options. `verify_worktrees` (0..100, default 0) bounds how many index
    // worktrees that no verified conversation covers, and that have no cached verdict yet, are
    // queued for a host-signed worktree.configuration.read. The listing never waits for it:
    // queued entries are reported in `pending` and worktreesVerified() announces each verdict.
    // An entry is shown only when the host echoes its ids and labels, and is otherwise rejected
    // as unsigned_index_entry, worktree_not_granted or verification_failed. A verdict is cached
    // per catalog scope (ids, labels, revisions); one without an answer, and a
    // worktree_not_granted one, is asked again after verifyRetryMilliseconds. Each shown worktree
    // has `verified` = "conversation" or "host_read".
    void projection(const QJsonObject& options, Callback done);
    // One bounded transcript window over Control v2, shaped as the local daemon's
    // session.transcript_window page. `window` takes snapshot_cursor (defaults to the session's
    // lastEventCursor), before_cursor (0 = newest turn), event_limit (<= 128), turn_limit
    // (<= 3) and byte_cap (4 KiB..512 KiB). Page backwards with the previous page's
    // before_cursor and the same snapshot_cursor. Large events are reassembled first.
    void transcriptWindow(const QJsonObject& session, const QJsonObject& window, Callback done);
    // Persist the prepared encrypted envelope before sending and retry that exact ciphertext.
    void prepareCommand(const QJsonObject& intent, const QJsonObject& plaintext, Callback done);
    // `wanted` is asked right before each send, after any wait for a token rotation: when it
    // answers false, nothing (more) is sent. Without it the command is always wanted.
    using Wanted = std::function<bool()>;
    void submit(const QJsonObject& encryptedIntent, Callback done, const Wanted& wanted = {});
    void command(const QJsonObject& submittedIntent, Callback done);
    // Commands scoped to a catalog worktree before a conversation exists there (session.create,
    // worktree.configuration.read, worktree.branches.read). `intent` names kind, workspaceId,
    // machineId, repositoryId and worktreeId (id and idempotencyKey are generated when absent).
    // The plaintext is sealed to the machine's pinned agreement key; the host seals its result
    // to this device and signs it with the pinned host key. Persist the prepared envelope and
    // retry that exact ciphertext, as for session commands.
    void prepareWorktreeCommand(const QJsonObject& intent, const QJsonObject& plaintext,
                                Callback done);
    void submitWorktreeCommand(const QJsonObject& envelope, Callback done,
                               const Wanted& wanted = {});
    // The command's state; a terminal one carries the verified, decrypted `result`.
    void worktreeCommand(const QJsonObject& envelope, Callback done);
    [[nodiscard]] static QByteArray commandAssociatedData(const QJsonObject& intent);

  signals:
    void signInFinished(const QString& error);
    // The relay refused the refresh credential: this client is signed out and every response
    // still in flight is fenced.
    void credentialRevoked();
    // A rotation of the session named other entitlements than the session had.
    void entitlementsChanged();
    // A worktree.configuration.read verdict landed: a new projection shows or rejects it.
    void worktreesVerified();

  private:
    friend class RemoteControlTestAccess;
    struct ProjectionState;
    void assembleProjection(const std::shared_ptr<ProjectionState>& state);
    struct WorktreeVerdict {
        // Empty when the host signed the same scope.
        QString reason;
        QString detail;
        // Milliseconds since the epoch after which it is asked again; 0 keeps it.
        qint64 until{0};
        // The names in the host's signed scope, the only ones shown.
        QString repositoryLabel;
        QString worktreeLabel;
        // Display-only marker from the host's signed scope; absent on older hosts.
        std::optional<bool> sidebarVisible;
    };
    [[nodiscard]] static QString worktreeVerdictKey(const QJsonObject& entry);
    [[nodiscard]] qint64 worktreeVerificationNow() const;
    void queueWorktreeVerification(const QJsonObject& entry);
    // Runs queued verifications, at most verifyConcurrency_ at a time.
    void pumpWorktreeVerification();
    QHash<QString, WorktreeVerdict> worktreeVerdicts_;
    QList<QJsonObject> verifyQueue_;
    QSet<QString> verifying_;
    quint64 verdictEpoch_{0};
    int verifyInFlight_{0};
    int verifyConcurrency_{4};
    int verifyTimeoutMilliseconds_{5000};
    int verifyRetryMilliseconds_{30000};
    std::function<qint64()> worktreeVerificationClock_;
    // A non-durable worktree command (a read): prepare, submit, then poll until it ends or the
    // timeout passes.
    void awaitWorktreeCommand(const QJsonObject& intent, const QJsonObject& plaintext,
                              int timeoutMilliseconds, Callback done);
    void pollWorktreeCommand(const QJsonObject& envelope, qint64 deadline, Callback done);
    struct RestoreState;
    void projectNext(const std::shared_ptr<ProjectionState>& state);
    void finishProjection(const std::shared_ptr<ProjectionState>& state);
    [[nodiscard]] bool hostPinned(const QString& machineId) const;
    void beginRoot(const std::shared_ptr<RestoreState>& state);
    void startRestore(const std::shared_ptr<RestoreState>& state, const QJsonObject& request,
                      const QJsonObject& payload);
    void pollRestore(const std::shared_ptr<RestoreState>& state);
    void restoreCompleted(const std::shared_ptr<RestoreState>& state, const QByteArray& bytes);
    void nextLargeEvent(const std::shared_ptr<RestoreState>& state);
    void requestLargeFragment(const std::shared_ptr<RestoreState>& state);
    void failRestore(const std::shared_ptr<RestoreState>& state, const QString& error);
    // "session:generation" -> host signing key version that sessionKeys() verified against a
    // pin. Content naming another version fails closed: it needs a new pairing (#88).
    QHash<QString, int> signerVersions_;
    [[nodiscard]] bool signedByVerifiedKey(const QString& sessionId, qint64 generation,
                                           const QJsonObject& content) const;
    // Restore responses are polled while the host works; tests shorten the interval.
    int restorePollMilliseconds_{250};
    using Reply = std::function<void(int, const QJsonValue&, const QString&)>;
    void request(const QByteArray& method, const QString& path, const QJsonValue& body,
                 const QString& bearer, Reply done);
    // `resend`: a request refused only because the session was rotated while it was in flight is
    // sent once more with the new access token.
    void authorized(const QByteArray& method, const QString& path, const QJsonValue& body,
                    Callback done, const Wanted& wanted = {}, bool resend = true);
    void accessToken(std::function<void(const QString&, const QString&)> done);
    [[nodiscard]] bool accessTokenFresh() const;
    // Rotates the session although its access token is still fresh.
    void rotateNow();
    // The relay refused the account a request that was sent with this access token.
    void entitlementRefused(const QString& token);
    // The session's entitlements, without the Relay once it was refused.
    [[nodiscard]] QJsonArray keptEntitlements() const;
    // Takes the refused Relay out of the session; false when the session did not name it.
    bool dropRefusedEntitlement();
    // Ends a rotation: `answered` when the relay refused it, so the session is as it was;
    // `changed` when the rotated session names other entitlements.
    void settleRefresh(const QString& failure, bool answered, bool changed = false);
    void sessionKeys(const QJsonObject& session,
                     std::function<void(const QByteArray&, const QString&)> done);
    void senderKey(const QString& id, int version,
                   std::function<void(const QByteArray&, const QString&)> done);
    // The relay-served key set of a host key version, accepted only when a pin names it.
    void hostKeys(const QString& id, int version,
                  std::function<void(const QJsonObject&, const QString&)> done);
    // The newest key version pinned for a machine; 0 when none is.
    [[nodiscard]] int pinnedVersion(const QString& machineId) const;
    bool validatePairing(const QJsonObject& ticket, QString* error);
    QUrl origin_;
    std::function<FrameSocket*(QObject*)> frameSocketFactory_;
    RelayFrameLink* frameLink_{nullptr};
    int frameBackoffInitial_{1000};
    int frameBackoffMaximum_{60000};
    std::unique_ptr<EventCursorStore> eventCursors_;
    daemon::CredentialStore credentials_;
    daemon::CloudCrypto crypto_{&credentials_};
    QNetworkAccessManager network_;
    QNetworkAccessManager* transport_{&network_};
    int requestTimeoutMilliseconds_{30000};
    // Replies that carried an HTTP status, and times the connection pool was dropped: a request
    // that timed out with neither changing since it was sent found the pool stuck.
    quint64 transportAnswers_{0};
    quint64 transportResets_{0};
    QJsonObject credential_;
    QHash<QString, QJsonObject> pairingClaims_;
    // Ticket id -> the host its QR code named.
    QHash<QString, QJsonObject> pairingHosts_;
    // "machine/version" -> host key fingerprint, written only by this client when it accepts a
    // pairing, in its own credential account: nothing the relay returns can add one (#88).
    QJsonObject hostPins_;
    bool hostPinsStored_{false};
    // A failed restore grants no migration/write authority. Recreate the client after
    // recovering OS-store access so all session and pin fields are loaded together.
    QString storageReadError_;
    bool storeHostPins(const QJsonObject& pins, QString* error);
    // A rotated credential that could not be stored yet; written again on the next access.
    bool credentialUnsaved_{false};
    QString installationId_;
    QString deviceId_;
    int keyVersion_{1};
    quint64 epoch_{0};
    quint64 pairingEpoch_{0};
    QPointer<daemon::BrowserSignIn> browserSignIn_;
    quint64 signInEpoch_{0};
    bool refreshing_{false};
    // The next access rotates the session first, however fresh its token is.
    bool rotationDue_{false};
    // The relay refused the account, and no rotation has settled since what it holds.
    bool relayRefused_{false};
    QList<std::function<void(const QString&, const QString&)>> refreshWaiters_;
};
} // namespace faifocode::remote
