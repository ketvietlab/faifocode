#include "RemoteControlFixture.h"
class RemoteControlClientTest final : public QObject {
    Q_OBJECT
  private slots:
    void init() { r03::resetCredentials(); }
    void hostPinReadFailureCannotBecomeLegacyAdoption() {
        const QUrl origin("https://synthetic.invalid/native/faifocode");
        FixtureTransport network;
        ControlV2Client previous(origin);
        EncryptedFixture fixture(previous, network);
        RemoteControlTestAccess::pinHost(previous, "second-host", 1, fixture.hostKeys);
        RemoteControlTestAccess::persist(previous);
        const auto before = r03::credentials;
        // Session restoration succeeds; only the following host-pin fetch fails.
        r03::failReadsOf = "host-pins";
        ControlV2Client restored(origin);
        r03::failReadsOf.clear();
        RemoteControlTestAccess::transport(restored, network);
        bool answered = false;
        RemoteControlTestAccess::hostKeys(
            restored, [&](const QJsonObject& keys, const QString& error) {
                answered = true;
                QVERIFY(keys.isEmpty());
                QVERIFY(error.contains("synthetic credential read failure"));
            });
        QTRY_VERIFY(answered);
        QVERIFY(r03::credentials == before);
        QVERIFY(RemoteControlTestAccess::hostPins(restored).isEmpty());
        QVERIFY(!restored.signedIn());
        ControlV2Client retried(origin);
        QCOMPARE(RemoteControlTestAccess::hostPins(retried),
                 RemoteControlTestAccess::hostPins(previous));
    }
    void browserSignInReturnsOnlyTheRelayPageAndCanBeCanceled() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        network.replies.insert(
            prefix + "/v2/auth/handoffs",
            QJsonObject{{"authorizationUrl", "https://synthetic.invalid/native/faifocode/signin"}});
        bool answered = false;
        client.startSignIn([&](const QJsonValue& value, const QString& error) {
            QVERIFY(error.isEmpty());
            QCOMPARE(value.toObject().value("authorizationUrl").toString(),
                     QStringLiteral("https://synthetic.invalid/native/faifocode/signin"));
            QVERIFY(!value.toObject().contains("accessToken"));
            answered = true;
        });
        QTRY_VERIFY(answered);
        QVERIFY(!client.signedIn());
        client.cancelSignIn();
        QVERIFY(!client.signedIn());
    }
    void pairingApprovalBindsTheLocalKeyAndCancellationCannotAcceptALateTicket() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        const auto own = client.identity();
        const auto keys = own.value("keys").toObject();
        const auto digest = QString::fromLatin1(
            QCryptographicHash::hash(CloudCrypto::canonical({"ticket", "remote-client", 1,
                                                             keys.value("agreementPublicKey"),
                                                             keys.value("signingPublicKey")}),
                                     QCryptographicHash::Sha256)
                .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
        CredentialStore hostStore("pairing-host");
        const QJsonObject host{
            {"machineId", "linux-host"},
            {"keyVersion", 1},
            {"fingerprint", CloudCrypto::keyFingerprint(CloudCrypto(&hostStore).publicKeys())}};
        QJsonObject ticket{
            {"id", "ticket"},
            {"machineId", "linux-host"},
            {"status", "claimed"},
            {"claimDigest", digest},
            {"claimedDevice", QJsonObject{{"id", "remote-client"},
                                          {"installationId", own.value("installationId")},
                                          {"platform", hostPlatform()},
                                          {"keyVersion", 1},
                                          {"status", "pending"}}}};
        network.replies.insert(prefix + "/v2/mobile/pairing/tickets/ticket/claim", ticket);
        bool answered = false;
        // A code that does not name its host's keys is refused before anything is claimed.
        client.claimPairing("ticket", QString(64, 'A'), "Desktop fixture",
                            {{"machineId", "linux-host"}, {"keyVersion", 1}},
                            [&](auto, auto error) {
                                QVERIFY(!error.isEmpty());
                                answered = true;
                            });
        QTRY_VERIFY(answered);
        QVERIFY(network.paths.isEmpty());
        answered = false;
        client.claimPairing("ticket", QString(64, 'A'), "Desktop fixture", host,
                            [&](auto, auto error) {
                                QVERIFY2(error.isEmpty(), qPrintable(error));
                                answered = true;
                            });
        QTRY_VERIFY(answered);
        ticket.insert("status", "approved");
        auto foreign = ticket;
        foreign.insert("machineId", "another-host");
        QVERIFY(!client.acceptPairing(foreign));
        network.paths.clear();
        network.replies.insert(prefix + "/v2/mobile/device/capabilities",
                               QJsonObject{{"capabilities", QJsonArray{"events.forward_only/1"}}});
        QVERIFY(client.acceptPairing(ticket));
        // Pairing lists the device's capabilities at once.
        QTRY_VERIFY(network.paths.contains(prefix + "/v2/mobile/device/capabilities"));
        // The host's keys from the QR code are pinned with the pairing.
        QCOMPARE(RemoteControlTestAccess::hostPins(client).value("linux-host/1"),
                 host.value("fingerprint"));
        answered = false;
        client.claimPairing("ticket", QString(64, 'A'), "Desktop fixture", host,
                            [&](auto, auto error) {
                                QVERIFY(!error.isEmpty());
                                answered = true;
                            });
        client.cancelPairing();
        QTRY_VERIFY(answered);
        QVERIFY(!client.acceptPairing(ticket));
    }
    void hostKeysUnwrapOnlyForTheAddressedClientAndSignedEventsAreDecoded() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        EncryptedFixture fixture(client, network);
        const auto event = fixture.event();
        const QString path = prefix + "/v2/mobile/sessions/opaque-session/events";
        network.replies.insert(path, QJsonObject{{"sessionId", "opaque-session"},
                                                 {"sessionGeneration", 3},
                                                 {"afterCursor", 0},
                                                 {"nextCursor", 1},
                                                 {"events", QJsonArray{event}}});
        bool answered = false;
        client.events(session, 0, [&](auto value, auto error) {
            QVERIFY2(error.isEmpty(), qPrintable(error));
            QCOMPARE(value.toObject()
                         .value("events")
                         .toArray()
                         .first()
                         .toObject()
                         .value("payload")
                         .toObject()
                         .value("delta")
                         .toString(),
                     "private fixture text");
            answered = true;
        });
        QTRY_VERIFY(answered);
        auto tampered = fixture.wrapped;
        tampered.insert("recipientDeviceId", "other-client");
        network.replies.insert(prefix + "/v2/mobile/sessions/opaque-session/keys",
                               QJsonArray{tampered});
        answered = false;
        client.events(session, 0, [&](auto, auto error) {
            QVERIFY(!error.isEmpty());
            answered = true;
        });
        QTRY_VERIFY(answered);
        // A prior valid key cannot make a changed envelope acceptable.
        tampered = fixture.wrapped;
        tampered.insert("signature", QString(86, 'A'));
        network.replies.insert(prefix + "/v2/mobile/sessions/opaque-session/keys",
                               QJsonArray{tampered});
        answered = false;
        client.events(session, 0, [&](auto, auto error) {
            QVERIFY(!error.isEmpty());
            answered = true;
        });
        QTRY_VERIFY(answered);
    }
    void hostKeysTheRelayServesMustMatchThePinFromPairing() {
        const QString keysPath = prefix + "/v2/mobile/device-keys/linux-host/1";
        const QString eventsPath = prefix + "/v2/mobile/sessions/opaque-session/events";
        CredentialStore relayStore("relay-host-substitute");
        const QJsonObject relayKeys = CloudCrypto(&relayStore).publicKeys();
        const auto read = [&](ControlV2Client& client) {
            QString failure;
            bool answered = false;
            client.events(session, 0, [&](auto, auto error) {
                failure = error;
                answered = true;
            });
            [&] { QTRY_VERIFY(answered); }();
            return failure;
        };
        {
            FixtureTransport network;
            ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
            EncryptedFixture fixture(client, network);
            network.replies.insert(eventsPath,
                                   QJsonObject{{"sessionId", "opaque-session"},
                                               {"sessionGeneration", 3},
                                               {"afterCursor", 0},
                                               {"nextCursor", 1},
                                               {"events", QJsonArray{fixture.event()}}});
            // The relay serves its own keys for the host: refused, whatever they sign.
            network.replies.insert(
                keysPath,
                QJsonObject{{"deviceId", "linux-host"}, {"keyVersion", 1}, {"keys", relayKeys}});
            QCOMPARE(read(client), QStringLiteral("This host is not paired with this computer."));
            network.replies.insert(keysPath, QJsonObject{{"deviceId", "linux-host"},
                                                         {"keyVersion", 1},
                                                         {"keys", fixture.hostKeys}});
            QCOMPARE(read(client), QString{});
        }
        {
            // Paired before pins: the first host keys are adopted once, then pinned.
            FixtureTransport network;
            ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
            EncryptedFixture fixture(client, network, false);
            network.replies.insert(eventsPath,
                                   QJsonObject{{"sessionId", "opaque-session"},
                                               {"sessionGeneration", 3},
                                               {"afterCursor", 0},
                                               {"nextCursor", 1},
                                               {"events", QJsonArray{fixture.event()}}});
            QCOMPARE(read(client), QString{});
            network.replies.insert(
                keysPath,
                QJsonObject{{"deviceId", "linux-host"}, {"keyVersion", 1}, {"keys", relayKeys}});
            QCOMPARE(read(client), QStringLiteral("This host is not paired with this computer."));
        }
    }
    void hostPinsTheRelayReturnsWithACredentialAreIgnored() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        EncryptedFixture fixture(client, network);
        CredentialStore relayStore("relay-pin-injection");
        const QJsonObject relayKeys = CloudCrypto(&relayStore).publicKeys();
        const QJsonObject injected{{"linux-host/1", CloudCrypto::keyFingerprint(relayKeys)},
                                   {"linux-host/2", CloudCrypto::keyFingerprint(relayKeys)}};
        // A refresh response naming pins changes nothing this client pinned.
        RemoteControlTestAccess::expireCredential(client);
        auto rotated = credential();
        rotated.insert("hostPins", injected);
        network.replies.insert(prefix + "/v2/auth/refresh", rotated);
        network.replies.insert(prefix + "/v2/mobile/worktrees", QJsonArray{});
        QString failure = "unanswered";
        client.listWorktrees([&](auto, auto error) { failure = error; });
        QTRY_VERIFY(failure != "unanswered");
        QCOMPARE(failure, QString{});
        QCOMPARE(RemoteControlTestAccess::hostPins(client),
                 (QJsonObject{{"linux-host/1", CloudCrypto::keyFingerprint(fixture.hostKeys)}}));
        network.replies.insert(
            prefix + "/v2/mobile/device-keys/linux-host/1",
            QJsonObject{{"deviceId", "linux-host"}, {"keyVersion", 1}, {"keys", relayKeys}});
        failure = "unanswered";
        client.events(session, 0, [&](auto, auto error) { failure = error; });
        QTRY_VERIFY(failure != "unanswered");
        QCOMPARE(failure, QStringLiteral("This host is not paired with this computer."));
        // Nor does a sign-in credential: a new account starts with no pins at all.
        auto signedIn = credential();
        signedIn.insert("hostPins", injected);
        QVERIFY(client.setCredential(signedIn));
        QVERIFY(RemoteControlTestAccess::hostPins(client).isEmpty());
    }
    void aFailedAccountSwitchOrSignOutNeverReopensHostAdoption() {
        const QUrl origin("https://synthetic.invalid/native/faifocode");
        CredentialStore relayStore("relay-after-storage-failure");
        const QJsonObject relayKeys = CloudCrypto(&relayStore).publicKeys();
        const auto refusesRelayKeys = [&](ControlV2Client& client, FixtureTransport& network,
                                          const QJsonObject& event, const QJsonObject& wrapped) {
            RemoteControlTestAccess::transport(client, network);
            network.replies.insert(prefix + "/v2/mobile/sessions/opaque-session/keys",
                                   QJsonArray{wrapped});
            network.replies.insert(prefix + "/v2/mobile/sessions/opaque-session/events",
                                   QJsonObject{{"sessionId", "opaque-session"},
                                               {"sessionGeneration", 3},
                                               {"afterCursor", 0},
                                               {"nextCursor", 1},
                                               {"events", QJsonArray{event}}});
            network.replies.insert(
                prefix + "/v2/mobile/device-keys/linux-host/1",
                QJsonObject{{"deviceId", "linux-host"}, {"keyVersion", 1}, {"keys", relayKeys}});
            QString failure = "unanswered";
            client.events(session, 0, [&](auto, auto error) { failure = error; });
            [&] { QTRY_VERIFY(failure != "unanswered"); }();
            return failure == QStringLiteral("This host is not paired with this computer.");
        };
        for (const bool signingOut : {false, true}) {
            r03::resetCredentials();
            FixtureTransport network;
            QJsonObject event;
            QJsonObject wrapped;
            {
                ControlV2Client client(origin);
                EncryptedFixture fixture(client, network);
                RemoteControlTestAccess::persist(client);
                event = fixture.event();
                wrapped = fixture.wrapped;
                if (signingOut) {
                    // The credential survives a failed removal; the pins do not.
                    r03::failRemovalsOf = "user-session";
                    network.replies.insert(prefix + "/v2/auth/logout", QJsonObject{{"ok", true}});
                    bool answered = false;
                    client.signOut([&](auto, auto) { answered = true; });
                    QTRY_VERIFY(answered);
                    r03::failRemovalsOf.clear();
                } else {
                    // The new account's credential cannot be written; the old pairing stays.
                    r03::failWritesTo = "user-session";
                    QVERIFY(!client.setCredential(credential("another-owner")));
                    r03::failWritesTo.clear();
                    QVERIFY(refusesRelayKeys(client, network, event, wrapped));
                }
            }
            // After a restart, the surviving pairing still adopts no host keys.
            FixtureTransport restarted;
            ControlV2Client client(origin);
            QVERIFY(refusesRelayKeys(client, restarted, event, wrapped));
        }
    }
    void terminalResultsRequireTheHostSignatureAndOriginalCommandScope() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        EncryptedFixture fixture(client, network);
        const QJsonObject intent{
            {"id", "result-command"},        {"idempotencyKey", "result-retry"},
            {"workspaceId", "workspace"},    {"machineId", "linux-host"},
            {"sessionId", "opaque-session"}, {"sessionGeneration", 3},
            {"kind", "session.start_turn"}};
        auto result = intent;
        result.insert("status", "completed");
        result.insert("resultCode", "ok");
        result.insert("attempt", 1);
        const auto aad = CloudCrypto::canonical(
            {"ketplus", 2, "command-result", "result-command", "workspace", "linux-host",
             "opaque-session", 3, 1, "completed", "ok", "opaque-session:3:1", 1, "linux-host", 1});
        result.insert("encryptedResult",
                      fixture.host.encrypt("{\"turnSequence\":9}", aad, "opaque-session", 3, 1,
                                           "linux-host", 1));
        const auto path = prefix + "/v2/mobile/commands/result-command";
        network.replies.insert(path, result);
        bool answered = false;
        client.command(intent, [&](auto value, auto error) {
            QVERIFY2(error.isEmpty(), qPrintable(error));
            QCOMPARE(value.toObject().value("result").toObject().value("turnSequence").toInt(), 9);
            QVERIFY(!value.toObject().contains("encryptedResult"));
            answered = true;
        });
        QTRY_VERIFY(answered);
        for (int mutation = 0; mutation < 3; ++mutation) {
            auto invalid = result;
            if (mutation == 0)
                invalid.insert("sessionGeneration", 4);
            if (mutation == 1)
                invalid.insert("resultCode", "changed");
            if (mutation == 2) {
                auto content = invalid.value("encryptedResult").toObject();
                content.insert("signature", QString(86, 'A'));
                invalid.insert("encryptedResult", content);
            }
            network.replies.insert(path, invalid);
            answered = false;
            client.command(intent, [&](auto value, auto error) {
                QVERIFY(!error.isEmpty());
                QVERIFY(value.isNull());
                answered = true;
            });
            QTRY_VERIFY(answered);
        }
    }
    void preparedCommandRetriesUseIdenticalCiphertextAndTheHostDecryptsIt() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        EncryptedFixture fixture(client, network);
        const QJsonObject intent{{"id", "command"},
                                 {"idempotencyKey", "same-retry"},
                                 {"workspaceId", "workspace"},
                                 {"machineId", "linux-host"},
                                 {"sessionId", "opaque-session"},
                                 {"sessionGeneration", 3},
                                 {"kind", "session.start_turn"},
                                 {"capability", "session.start_turn"}};
        bool answered = false;
        QJsonObject prepared;
        client.prepareCommand(intent, {{"prompt", "private fixture prompt"}},
                              [&](auto value, auto error) {
                                  QVERIFY(error.isEmpty());
                                  prepared = value.toObject();
                                  answered = true;
                              });
        QTRY_VERIFY(answered);
        QVERIFY(!QJsonDocument(prepared).toJson().contains("private fixture prompt"));
        const auto clientSigning = CloudCrypto::fromBase64Url(
            client.identity().value("keys").toObject().value("signingPublicKey").toString());
        QString error;
        const auto decrypted = fixture.host.decrypt(
            prepared.value("content").toObject(), ControlV2Client::commandAssociatedData(prepared),
            clientSigning, "opaque-session", 3, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(QJsonDocument::fromJson(decrypted).object().value("prompt").toString(),
                 "private fixture prompt");
        const auto path = prefix + "/v2/mobile/sessions/opaque-session/commands";
        network.replies.insert(path, QJsonObject{{"id", "command"}, {"status", "queued"}});
        QByteArray first;
        for (int attempt = 0; attempt < 2; ++attempt) {
            answered = false;
            client.submit(prepared, [&](auto, auto failure) {
                QVERIFY(failure.isEmpty());
                answered = true;
            });
            QTRY_VERIFY(answered);
            if (attempt == 0)
                first = network.bodies.last();
            else
                QCOMPARE(network.bodies.last(), first);
        }
    }
    void accountReplacementFencesPendingReads() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        network.replies.insert(prefix + "/v2/mobile/worktrees", QJsonArray{});
        bool answered = false;
        client.listWorktrees([&](auto value, auto error) {
            QVERIFY(!error.isEmpty());
            QVERIFY(value.isNull());
            answered = true;
        });
        QVERIFY(client.setCredential(credential("another-owner")));
        QTRY_VERIFY(answered);
    }
    void revokedRefreshFencesAlreadyPendingReads() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        network.replies.insert(prefix + "/v2/mobile/sessions", QJsonArray{});
        bool pendingAnswered = false;
        client.listSessions([&](auto value, auto error) {
            QVERIFY(!error.isEmpty());
            QVERIFY(value.isNull());
            pendingAnswered = true;
        });
        auto pending = network.latestReply;
        pending->blockSignals(true);
        RemoteControlTestAccess::expireCredential(client);
        const auto path = prefix + "/v2/auth/refresh";
        network.replies.insert(path, QJsonObject{{"code", "user_session_revoked"}});
        network.statuses.insert(path, 401);
        bool refreshAnswered = false;
        client.listWorktrees([&](auto, auto error) {
            QVERIFY(!error.isEmpty());
            refreshAnswered = true;
        });
        QTRY_VERIFY(refreshAnswered);
        QVERIFY(!pendingAnswered);
        QVERIFY(pending);
        pending->blockSignals(false);
        QVERIFY(QMetaObject::invokeMethod(pending.data(), "finished", Qt::DirectConnection));
        QTRY_VERIFY(pendingAnswered);
    }
    void signOutReportsFailureToRemovePersistedCredentials() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        network.replies.insert(prefix + "/v2/auth/logout", QJsonObject{{"ok", true}});
        r03::failRemovals = true;
        bool answered = false;
        client.signOut([&](auto, auto error) {
            QVERIFY(!error.isEmpty());
            answered = true;
        });
        QTRY_VERIFY(answered);
        client.listSessions([&](auto, auto error) { QVERIFY(!error.isEmpty()); });
        QCOMPARE(network.paths.size(), 1);
    }
    void signOutRevokesTheServerSessionEvenWithAnExpiredAccessToken() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        RemoteControlTestAccess::expireCredential(client);
        network.replies.insert(prefix + "/v2/auth/refresh", credential());
        network.replies.insert(prefix + "/v2/auth/logout", QJsonObject{{"ok", true}});
        QString failure = "unanswered";
        client.signOut([&](auto, auto error) { failure = error; });
        QTRY_VERIFY(failure != "unanswered");
        QCOMPARE(failure, QString{});
        QCOMPARE(network.paths,
                 (QList<QString>{prefix + "/v2/auth/refresh", prefix + "/v2/auth/logout"}));

        // A 401 left the refresh token valid on the server: not a clean sign-out.
        QVERIFY(client.setCredential(credential()));
        network.statuses.insert(prefix + "/v2/auth/logout", 401);
        failure = "unanswered";
        client.signOut([&](auto, auto error) { failure = error; });
        QTRY_VERIFY(failure != "unanswered");
        QCOMPARE(failure, QStringLiteral("Local sign-out completed; remote revocation failed."));
    }
    void aRotatedCredentialThatCannotBeStoredKeepsThisProcessSignedIn() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        RemoteControlTestAccess::paired(client);
        CredentialStore hostStore("rotation-host");
        RemoteControlTestAccess::pinHost(client, "linux-host", 1,
                                         CloudCrypto(&hostStore).publicKeys());
        RemoteControlTestAccess::expireCredential(client);
        auto rotated = credential();
        rotated.insert("accessToken", "faifocode_access_" + QString(43, 'C'));
        rotated.insert("refreshToken", "faifocode_refresh_" + QString(43, 'D'));
        network.replies.insert(prefix + "/v2/auth/refresh", rotated);
        network.replies.insert(prefix + "/v2/mobile/worktrees", QJsonArray{});
        const auto stored = [] {
            for (auto it = r03::credentials.cbegin(); it != r03::credentials.cend(); ++it)
                if (it.key().endsWith("/user-session"))
                    return QJsonDocument::fromJson(it.value()).object();
            return QJsonObject{};
        };
        r03::failWritesTo = "user-session";
        QString failure = "unanswered";
        client.listWorktrees([&](auto, auto error) { failure = error; });
        QTRY_VERIFY(failure != "unanswered");
        QCOMPARE(failure, QString{});
        QCOMPARE(RemoteControlTestAccess::credential(client).value("refreshToken"),
                 rotated.value("refreshToken"));
        QVERIFY(stored().value("refreshToken") != rotated.value("refreshToken"));
        // The next access stores it, keeping the host pins.
        r03::failWritesTo.clear();
        failure = "unanswered";
        client.listWorktrees([&](auto, auto error) { failure = error; });
        QTRY_VERIFY(failure != "unanswered");
        QCOMPARE(stored().value("refreshToken"), rotated.value("refreshToken"));
        QVERIFY(RemoteControlTestAccess::hostPins(client).contains("linux-host/1"));
    }
    void aRotationWithoutEntitlementsKeepsTheSessionsEntitlements() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        const QJsonArray pro{QStringLiteral("ketplus.relay")};
        RemoteControlTestAccess::entitle(client, pro);
        RemoteControlTestAccess::expireCredential(client);
        // A rotation that names none keeps them: Desktop must not hide the Relay after a refresh.
        network.replies.insert(prefix + "/v2/auth/refresh", credential());
        network.replies.insert(prefix + "/v2/mobile/worktrees", QJsonArray{});
        QString failure = "unanswered";
        client.listWorktrees([&](auto, auto error) { failure = error; });
        QTRY_VERIFY(failure != "unanswered");
        QCOMPARE(failure, QString{});
        QCOMPARE(client.entitlements(), std::optional<QStringList>(QStringList{"ketplus.relay"}));
        // A rotation that names them is the service's answer, even an empty one.
        RemoteControlTestAccess::expireCredential(client);
        auto rotated = credential();
        rotated.insert("entitlements", QJsonArray{});
        network.replies.insert(prefix + "/v2/auth/refresh", rotated);
        failure = "unanswered";
        client.listWorktrees([&](auto, auto error) { failure = error; });
        QTRY_VERIFY(failure != "unanswered");
        QCOMPARE(client.entitlements(), std::optional<QStringList>(QStringList{}));
    }
    void refusedRequestsReadTheEntitlementsAgainOnce() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        RemoteControlTestAccess::entitle(client, {"ketplus.relay"});
        const auto refresh = prefix + "/v2/auth/refresh";
        const auto worktrees = prefix + "/v2/mobile/worktrees";
        auto rotated = credential();
        rotated.insert("accessToken", "faifocode_access_" + QString(43, 'C'));
        rotated.insert("refreshToken", "faifocode_refresh_" + QString(43, 'D'));
        rotated.insert("entitlements", QJsonArray{});
        network.replies.insert(refresh, rotated);
        network.replies.insert(worktrees, QJsonObject{{"code", "entitlement_required"}});
        network.statuses.insert(worktrees, 403);
        QSignalSpy changed(&client, &ControlV2Client::entitlementsChanged);
        QStringList failures;
        const auto ask = [&] {
            client.listWorktrees([&](auto, auto error) { failures.append(error); });
        };
        ask();
        ask();
        ask();
        QTRY_COMPARE(changed.size(), 1);
        QTRY_COMPARE(failures.size(), 3);
        QCOMPARE(failures, QStringList(3, "entitlement_required"));
        QCOMPARE(client.entitlements(), std::optional<QStringList>(QStringList{}));
        ask();
        QTRY_COMPARE(failures.size(), 4);
        QTest::qWait(50);
        QCOMPARE(network.paths.count(refresh), 1);
        // Asked to, it reads them again although the access token is still fresh.
        rotated.insert("accessToken", "faifocode_access_" + QString(43, 'E'));
        rotated.insert("refreshToken", "faifocode_refresh_" + QString(43, 'F'));
        rotated.insert("entitlements", QJsonArray{"ketplus.relay"});
        network.replies.insert(refresh, rotated);
        client.refreshEntitlements();
        QTRY_COMPARE(changed.size(), 2);
        QCOMPARE(network.paths.count(refresh), 2);
        QCOMPARE(client.entitlements(), std::optional<QStringList>(QStringList{"ketplus.relay"}));
    }
    // The first rotation still names the Relay; the relay refuses the account again later.
    void aLaterRefusalReadsTheEntitlementsAgain() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        RemoteControlTestAccess::entitle(client, {"ketplus.relay"});
        const auto refresh = prefix + "/v2/auth/refresh";
        const auto worktrees = prefix + "/v2/mobile/worktrees";
        const auto rotateTo = [&](const QChar letter, const QJsonArray& entitlements) {
            auto rotated = credential();
            rotated.insert("accessToken", "faifocode_access_" + QString(43, letter));
            rotated.insert("refreshToken", "faifocode_refresh_" + QString(43, letter));
            rotated.insert("entitlements", entitlements);
            network.replies.insert(refresh, rotated);
        };
        network.replies.insert(worktrees, QJsonObject{{"code", "entitlement_required"}});
        network.statuses.insert(worktrees, 403);
        QSignalSpy changed(&client, &ControlV2Client::entitlementsChanged);
        int refused = 0;
        const auto askTwice = [&] {
            for (int request = 0; request < 2; ++request)
                client.listWorktrees([&](auto, auto error) {
                    QCOMPARE(error, QStringLiteral("entitlement_required"));
                    ++refused;
                });
        };
        rotateTo('C', {"ketplus.relay"});
        askTwice();
        QTRY_COMPARE(refused, 2);
        QTest::qWait(50);
        QCOMPARE(network.paths.count(refresh), 1);
        QCOMPARE(changed.size(), 0);
        QCOMPARE(client.entitlements(), std::optional<QStringList>(QStringList{"ketplus.relay"}));

        rotateTo('D', {});
        askTwice();
        QTRY_COMPARE(refused, 4);
        QTRY_COMPARE(changed.size(), 1);
        QCOMPARE(client.entitlements(), std::optional<QStringList>(QStringList{}));
        // The session now says what the relay says: another refusal asks nothing.
        askTwice();
        QTRY_COMPARE(refused, 6);
        QTest::qWait(50);
        QCOMPARE(network.paths.count(refresh), 2);
    }
    // The relay refused the account, and the rotation does not say what it holds.
    void aRefusedEntitlementIsNotKeptByASilentRotation_data() {
        QTest::addColumn<bool>("rotated");
        QTest::newRow("names-no-entitlements") << true;
        QTest::newRow("rotation-refused") << false;
    }
    void aRefusedEntitlementIsNotKeptByASilentRotation() {
        QFETCH(bool, rotated);
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        RemoteControlTestAccess::entitle(client, {"ketplus.relay", "other"});
        const auto refresh = prefix + "/v2/auth/refresh";
        const auto worktrees = prefix + "/v2/mobile/worktrees";
        auto next = credential();
        next.insert("accessToken", "faifocode_access_" + QString(43, 'C'));
        next.insert("refreshToken", "faifocode_refresh_" + QString(43, 'D'));
        network.replies.insert(refresh, rotated ? next : QJsonObject{{"code", "rate_limited"}});
        network.statuses.insert(refresh, rotated ? 200 : 429);
        network.replies.insert(worktrees, QJsonObject{{"code", "entitlement_required"}});
        network.statuses.insert(worktrees, 403);
        QSignalSpy changed(&client, &ControlV2Client::entitlementsChanged);
        QString failure;
        client.listWorktrees([&](auto, auto error) { failure = error; });
        QTRY_COMPARE(changed.size(), 1);
        QCOMPARE(failure, QStringLiteral("entitlement_required"));
        const std::optional<QStringList> others(QStringList{"other"});
        QCOMPARE(client.entitlements(), others);
        QCOMPARE(network.paths.count(refresh), 1);
        // The next start of the app knows it too.
        ControlV2Client restarted(QUrl("https://synthetic.invalid/native/faifocode"));
        QCOMPARE(restarted.entitlements(), others);
        // Still unnamed, it does not come back by itself.
        next.insert("accessToken", "faifocode_access_" + QString(43, 'E'));
        network.replies.insert(refresh, next);
        network.statuses.insert(refresh, 200);
        client.refreshEntitlements();
        QTRY_COMPARE(network.paths.count(refresh), 2);
        QTest::qWait(50);
        QCOMPARE(client.entitlements(), others);
        QCOMPARE(changed.size(), 1);
        // Named again, it does.
        next.insert("accessToken", "faifocode_access_" + QString(43, 'F'));
        next.insert("entitlements", QJsonArray{"ketplus.relay", "other"});
        network.replies.insert(refresh, next);
        client.refreshEntitlements();
        QTRY_COMPARE(changed.size(), 2);
        QCOMPARE(client.entitlements(),
                 std::optional<QStringList>(QStringList{"ketplus.relay", "other"}));
    }
    void aFailedEntitlementReadKeepsTheSessionWorking() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        const auto refresh = prefix + "/v2/auth/refresh";
        network.replies.insert(refresh, QJsonObject{{"code", "rate_limited"}});
        network.statuses.insert(refresh, 429);
        network.replies.insert(prefix + "/v2/mobile/worktrees", QJsonArray{});
        client.refreshEntitlements();
        QString failure = "unanswered";
        // Held for the rotation, then sent with the token that still works.
        client.listWorktrees([&](auto, auto error) { failure = error; });
        QTRY_VERIFY(failure != "unanswered");
        QCOMPARE(failure, QString{});
        QCOMPARE(network.paths, (QList<QString>{refresh, prefix + "/v2/mobile/worktrees"}));
        QVERIFY(client.signedIn());
    }
    void aRequestOvertakenByARotationIsSentAgainOnce() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        int asked = 0;
        bool alwaysInvalid = false;
        network.handler = [&](const QNetworkRequest& request,
                              const QByteArray&) -> std::optional<std::pair<int, QJsonObject>> {
            if (request.url().path().endsWith("/v2/auth/refresh")) {
                auto rotated = credential();
                rotated.insert("accessToken", "faifocode_access_" + QString(43, 'C'));
                rotated.insert("refreshToken", "faifocode_refresh_" + QString(43, 'D'));
                return std::pair{200, rotated};
            }
            ++asked;
            if (alwaysInvalid || request.rawHeader("Authorization").endsWith('A'))
                return std::pair{401, QJsonObject{{"code", "invalid_access"}}};
            return std::nullopt;
        };
        network.replies.insert(prefix + "/v2/mobile/worktrees", QJsonArray{});
        QString failure = "unanswered";
        client.listWorktrees([&](auto, auto error) { failure = error; });
        client.refreshEntitlements(); // the relay drops the old access token meanwhile
        QTRY_VERIFY(failure != "unanswered");
        QCOMPARE(failure, QString{});
        QCOMPARE(asked, 2);
        // Refused with the current token, it is not sent again.
        alwaysInvalid = true;
        failure = "unanswered";
        client.listWorktrees([&](auto, auto error) { failure = error; });
        QTRY_VERIFY(failure != "unanswered");
        QCOMPARE(failure, QStringLiteral("invalid_access"));
        QCOMPARE(asked, 3);
    }
    void refreshRetriesKeepOneOperationIdentityAfterTransportLoss() {
        FixtureTransport network;
        ControlV2Client client(QUrl("https://synthetic.invalid/native/faifocode"));
        RemoteControlTestAccess::transport(client, network);
        QVERIFY(client.setCredential(credential()));
        RemoteControlTestAccess::expireCredential(client);
        const auto path = prefix + "/v2/auth/refresh";
        network.replies.insert(path, QJsonObject{{"code", "temporary_failure"}});
        network.statuses.insert(path, 503);
        bool answered = false;
        client.listWorktrees([&](auto, auto error) {
            QVERIFY(!error.isEmpty());
            answered = true;
        });
        QTRY_VERIFY(answered);
        const auto first = QJsonDocument::fromJson(network.bodies.last()).object();
        network.replies.insert(path, credential());
        network.statuses.insert(path, 200);
        network.replies.insert(prefix + "/v2/mobile/worktrees", QJsonArray{});
        answered = false;
        client.listWorktrees([&](auto, auto error) {
            QVERIFY(error.isEmpty());
            answered = true;
        });
        QTRY_VERIFY(answered);
        const auto second =
            QJsonDocument::fromJson(network.bodies.at(network.bodies.size() - 2)).object();
        QCOMPARE(second.value("operationId"), first.value("operationId"));
        QCOMPARE(second.value("installationId"), first.value("installationId"));
    }
};
QTEST_GUILESS_MAIN(RemoteControlClientTest)
#include "RemoteControlClientTest.moc"
