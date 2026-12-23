// A relay connection whose TLS handshake never completes must not hold Desktop's Control v2
// client offline.
#include "RemoteControlFixture.h"
#include "cloud-privacy/StalledTlsRelay.h"
#include <memory>
#include <optional>

using faifocode::testing::Identity;
using Relay = faifocode::testing::StalledTlsRelay;

namespace {
struct Outcome {
    bool done = false;
    int status = -1;
    QString error;
};
} // namespace

class RemoteStalledTransportTest final : public QObject {
    Q_OBJECT

    // Made after the TLS backend is chosen: a certificate object makes Qt choose one.
    std::optional<Identity> identity_;
    std::unique_ptr<Relay> relay_;
    std::unique_ptr<ControlV2Client> client_;

    std::shared_ptr<Outcome> send(const QString& path) {
        auto outcome = std::make_shared<Outcome>();
        RemoteControlTestAccess::request(
            *client_, path, [outcome](int status, const QJsonValue&, const QString& error) {
                outcome->done = true;
                outcome->status = status;
                outcome->error = error;
            });
        return outcome;
    }

  private slots:
    void initTestCase() {
        faifocode::testing::useShippedTlsBackend();
        identity_ = faifocode::testing::localhostIdentity();
        QVERIFY(!identity_->certificate.isNull());
        QVERIFY(!identity_->key.isNull());
        faifocode::testing::trust(*identity_);
    }

    void init() {
        relay_ = std::make_unique<Relay>(*identity_);
        client_ = std::make_unique<ControlV2Client>(
            QUrl(QStringLiteral("https://localhost:%1").arg(relay_->serverPort())));
        RemoteControlTestAccess::requestTimeout(*client_, 700);
    }

    void cleanup() {
        client_.reset();
        relay_.reset();
    }

    // Before the fix every request queued behind the stalled handshake and timed out.
    void aStalledHandshakeIsDroppedAfterItsTimeout() {
        relay_->stalled = 1;
        const auto first = send("/v2/mobile/sessions");
        const auto queued = send("/v2/machines");
        QTRY_VERIFY_WITH_TIMEOUT(first->done && queued->done, 5000);
        QCOMPARE(first->status, 0);
        QCOMPARE(queued->status, 0);
        QVERIFY(!first->error.isEmpty());
        QVERIFY(!queued->error.isEmpty());
        QCOMPARE(relay_->connections, 1);

        const auto next = send("/v2/mobile/sessions");
        QTRY_VERIFY_WITH_TIMEOUT(next->done, 5000);
        QVERIFY2(next->status == 202, qPrintable(next->error));
        QVERIFY(next->error.isEmpty());
        QCOMPARE(relay_->connections, 2);
    }

    // A relay that answers other requests is alive: one slow route does not reconnect the rest.
    void anAnsweredTimeoutKeepsTheConnections() {
        relay_->hangingPaths.insert("/v2/mobile/worktrees");
        const auto warm = send("/v2/mobile/sessions");
        QTRY_VERIFY_WITH_TIMEOUT(warm->done, 5000);
        QVERIFY2(warm->status == 202, qPrintable(warm->error));
        const auto hanging = send("/v2/mobile/worktrees");
        const auto answered = send("/v2/mobile/sessions");
        QTRY_VERIFY_WITH_TIMEOUT(hanging->done && answered->done, 5000);
        QCOMPARE(answered->status, 202);
        QCOMPARE(hanging->status, 0);
        const int before = relay_->connections;

        const auto next = send("/v2/mobile/sessions");
        QTRY_VERIFY_WITH_TIMEOUT(next->done, 5000);
        QVERIFY2(next->status == 202, qPrintable(next->error));
        QCOMPARE(relay_->connections, before);
    }
};

QTEST_GUILESS_MAIN(RemoteStalledTransportTest)
#include "RemoteStalledTransportTest.moc"
