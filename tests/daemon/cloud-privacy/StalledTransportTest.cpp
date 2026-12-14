// A relay connection whose TLS handshake never completes must not hold the engine offline.
#include "CloudPrivacyTestAccess.h"
#include "MemoryCredentials.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

using namespace faifocode::daemon;
using Access = CloudPrivacyTestAccess;

namespace {
struct Identity {
    QSslCertificate certificate;
    QSslKey key;
};

QByteArray pem(const std::function<int(BIO*)>& write) {
    BIO* bio = BIO_new(BIO_s_mem());
    QByteArray bytes;
    if (write(bio) == 1) {
        char* data = nullptr;
        const long size = BIO_get_mem_data(bio, &data);
        bytes = QByteArray(data, int(size));
    }
    BIO_free(bio);
    return bytes;
}

// A throwaway self-signed identity for localhost, made for this test run only.
Identity localhostIdentity() {
    EVP_PKEY* key = EVP_RSA_gen(2048);
    X509* certificate = X509_new();
    X509_set_version(certificate, 2);
    ASN1_INTEGER_set(X509_get_serialNumber(certificate), 1);
    X509_gmtime_adj(X509_getm_notBefore(certificate), -60);
    X509_gmtime_adj(X509_getm_notAfter(certificate), 3600);
    X509_set_pubkey(certificate, key);
    X509_NAME* name = X509_NAME_new();
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC,
                               reinterpret_cast<const unsigned char*>("localhost"), -1, -1, 0);
    X509_set_subject_name(certificate, name);
    X509_set_issuer_name(certificate, name);
    X509_NAME_free(name);
    X509_EXTENSION* names =
        X509V3_EXT_conf_nid(nullptr, nullptr, NID_subject_alt_name, "DNS:localhost");
    X509_add_ext(certificate, names, -1);
    X509_EXTENSION_free(names);
    X509_sign(certificate, key, EVP_sha256());
    Identity identity{QSslCertificate(pem([certificate](BIO* bio) {
                          return PEM_write_bio_X509(bio, certificate);
                      })),
                      QSslKey(pem([key](BIO* bio) {
                                  return PEM_write_bio_PrivateKey(bio, key, nullptr, nullptr, 0,
                                                                  nullptr, nullptr);
                              }),
                              QSsl::Rsa)};
    X509_free(certificate);
    EVP_PKEY_free(key);
    return identity;
}

// Answers 202 on every connection except the ones told to stall, which read the client's hello
// and never answer it, as a path that died after the TCP handshake does.
class Relay final : public QTcpServer {
  public:
    explicit Relay(Identity identity) : identity_(std::move(identity)) {
        if (!listen(QHostAddress::LocalHost))
            qFatal("Synthetic relay did not listen");
    }
    int connections = 0;
    int stalled = 0;
    QSet<QByteArray> hangingPaths;

  protected:
    void incomingConnection(qintptr descriptor) override {
        ++connections;
        if (stalled > 0) {
            --stalled;
            auto* socket = new QTcpSocket(this);
            socket->setSocketDescriptor(descriptor);
            return;
        }
        auto* socket = new QSslSocket(this);
        socket->setSocketDescriptor(descriptor);
        socket->setLocalCertificate(identity_.certificate);
        socket->setPrivateKey(identity_.key);
        connect(socket, &QSslSocket::readyRead, socket, [this, socket] {
            buffer_[socket] += socket->readAll();
            const QByteArray request = buffer_.value(socket);
            if (!request.contains("\r\n\r\n"))
                return;
            buffer_.remove(socket);
            const QByteArray path = request.split(' ').value(1);
            if (hangingPaths.contains(path))
                return;
            socket->write("HTTP/1.1 202 Accepted\r\nContent-Type: application/json\r\n"
                          "Content-Length: 2\r\n\r\n{}");
        });
        socket->startServerEncryption();
    }

  private:
    Identity identity_;
    QHash<QSslSocket*, QByteArray> buffer_;
};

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
        const Identity identity = localhostIdentity();
        QVERIFY(!identity.certificate.isNull());
        QVERIFY(!identity.key.isNull());
        QSslConfiguration trust = QSslConfiguration::defaultConfiguration();
        trust.addCaCertificate(identity.certificate);
        QSslConfiguration::setDefaultConfiguration(trust);
        identity_ = identity;
    }

    void init() {
        journal_ = std::make_unique<LocalJournal>(directory_.filePath(
            QStringLiteral("journal-%1.sqlite").arg(QTest::currentTestFunction())));
        provider_ = std::make_unique<CodexAdapter>(QStringLiteral("/nonexistent/provider"));
        host_ = std::make_unique<SessionHost>(journal_.get(), provider_.get());
        relay_ = std::make_unique<Relay>(identity_);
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

    // Before the fix every request queued behind the stalled handshake and timed out.
    void aStalledHandshakeIsDroppedAfterItsTimeout() {
        relay_->stalled = 1;
        const auto first = send("/v2/daemon/heartbeat");
        const auto queued = send("/v2/commands:poll");
        QTRY_VERIFY_WITH_TIMEOUT(first->done && queued->done, 5000);
        QCOMPARE(first->status, 0);
        QCOMPARE(queued->status, 0);
        QCOMPARE(relay_->connections, 1);

        const auto next = send("/v2/daemon/heartbeat");
        QTRY_VERIFY_WITH_TIMEOUT(next->done, 5000);
        QCOMPARE(next->status, 202);
        QVERIFY(next->error.isEmpty());
        QCOMPARE(relay_->connections, 2);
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
    Identity identity_;
};

QTEST_GUILESS_MAIN(StalledTransportTest)
#include "StalledTransportTest.moc"
