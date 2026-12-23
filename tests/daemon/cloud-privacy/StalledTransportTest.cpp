// A relay connection whose TLS handshake never completes must not hold the engine offline.
#include "CloudPrivacyTestAccess.h"
#include "MemoryCredentials.h"
#include "StalledTlsRelay.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <limits>
#include <memory>
#include <optional>

using namespace faifocode::daemon;
using Access = CloudPrivacyTestAccess;
using faifocode::testing::Identity;
using Relay = faifocode::testing::StalledTlsRelay;

namespace {
struct Outcome {
    bool done = false;
    int status = -1;
    QString error;
};
} // namespace

class StalledTransportTest final : public QObject {
    Q_OBJECT

    QTemporaryDir directory_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<CodexAdapter> provider_;
    std::unique_ptr<SessionHost> host_;
    std::unique_ptr<Relay> relay_;
    std::unique_ptr<QNetworkAccessManager> network_;
    std::unique_ptr<CloudControlClient> client_;

    std::shared_ptr<Outcome> send(const QString& path) {
        auto outcome = std::make_shared<Outcome>();
        Access::request(*client_, path,
                        [outcome](int status, const QJsonValue&, const QString& error) {
                            outcome->done = true;
                            outcome->status = status;
                            outcome->error = error;
                        });
        return outcome;
    }

  private slots:
    void initTestCase() {
        faifocode::testing::useShippedTlsBackend();
        const Identity identity = faifocode::testing::localhostIdentity();
        QVERIFY(!identity.certificate.isNull());
        QVERIFY(!identity.key.isNull());
        faifocode::testing::trust(identity);
        identity_ = identity;
    }

    void init() {
        journal_ = std::make_unique<LocalJournal>(directory_.filePath(
            QStringLiteral("journal-%1.sqlite").arg(QTest::currentTestFunction())));
        provider_ = std::make_unique<CodexAdapter>(QStringLiteral("/nonexistent/provider"));
        host_ = std::make_unique<SessionHost>(journal_.get(), provider_.get());
        relay_ = std::make_unique<Relay>(*identity_);
        network_ = std::make_unique<QNetworkAccessManager>();
        client_ = std::make_unique<CloudControlClient>(journal_.get(), host_.get());
        Access::configure(*client_, *network_,
                          QUrl(QStringLiteral("https://localhost:%1").arg(relay_->serverPort())));
        Access::requestTimeout(*client_, 700);
    }

    void cleanup() {
        client_.reset();
        network_.reset();
        relay_.reset();
        host_.reset();
        provider_.reset();
        journal_.reset();
    }

    // Before the fix every request queued behind the stalled handshakes and timed out. The engine
    // speaks HTTP/1.1, so Qt opens one connection per request, up to six, where localhost has a
    // single address family, and one until its handshake ends where it has both. Six requests
    // against a relay that stalls every handshake hold all of Qt's slots either way.
    void aStalledHandshakeIsDroppedAfterItsTimeout() {
        relay_->stalled = std::numeric_limits<int>::max();
        QList<std::shared_ptr<Outcome>> held;
        for (int request = 0; request < 6; ++request)
            held.append(send(request == 0 ? "/v2/daemon/heartbeat" : "/v2/commands:poll"));
        const auto ended = [&held] {
            return std::all_of(held.cbegin(), held.cend(),
                               [](const auto& outcome) { return outcome->done; });
        };
        QTRY_VERIFY_WITH_TIMEOUT(ended(), 5000);
        for (const auto& outcome : std::as_const(held))
            QCOMPARE(outcome->status, 0);
        const int stalled = relay_->connections;
        QVERIFY(stalled >= 1);

        relay_->stalled = 0;
        const auto next = send("/v2/daemon/heartbeat");
        QTRY_VERIFY_WITH_TIMEOUT(next->done, 5000);
        QCOMPARE(next->status, 202);
        QVERIFY(next->error.isEmpty());
        QVERIFY(relay_->connections > stalled);
    }

    // A relay that answers other requests is alive: one slow route does not reconnect the rest.
    void anAnsweredTimeoutKeepsTheConnections() {
        relay_->hangingPaths.insert("/v2/events:append");
        const auto warm = send("/v2/daemon/heartbeat");
        QTRY_VERIFY_WITH_TIMEOUT(warm->done, 5000);
        QCOMPARE(warm->status, 202);
        const auto hanging = send("/v2/events:append");
        const auto answered = send("/v2/daemon/heartbeat");
        QTRY_VERIFY_WITH_TIMEOUT(hanging->done && answered->done, 5000);
        QCOMPARE(answered->status, 202);
        QCOMPARE(hanging->status, 0);
        const int before = relay_->connections;

        const auto next = send("/v2/daemon/heartbeat");
        QTRY_VERIFY_WITH_TIMEOUT(next->done, 5000);
        QCOMPARE(next->status, 202);
        QCOMPARE(relay_->connections, before);
    }

  private:
    // Made after the TLS backend is chosen: a certificate object makes Qt choose one.
    std::optional<Identity> identity_;
};

QTEST_GUILESS_MAIN(StalledTransportTest)
#include "StalledTransportTest.moc"
