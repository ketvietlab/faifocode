#pragma once
// A loopback HTTPS relay for client transport tests: a self-signed localhost identity made for
// the test run only, and connections that can stall in the TLS handshake as a path that died
// after the TCP handshake does.
#include <QDebug>
#include <QHash>
#include <QSet>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <functional>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

namespace faifocode::testing {
struct Identity {
    QSslCertificate certificate;
    QSslKey key;
};

inline QByteArray pem(const std::function<int(BIO*)>& write) {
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
inline Identity localhostIdentity() {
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
    // Apple's trust policy refuses a TLS server certificate that does not name this use, also
    // when its issuer is trusted. OpenSSL accepts one without it.
    X509_EXTENSION* usage = X509V3_EXT_conf_nid(nullptr, nullptr, NID_ext_key_usage, "serverAuth");
    X509_add_ext(certificate, usage, -1);
    X509_EXTENSION_free(usage);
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

// A second listener that hands its connections to the first.
class ForwardingServer final : public QTcpServer {
  public:
    std::function<void(qintptr)> accept;

  protected:
    void incomingConnection(qintptr descriptor) override { accept(descriptor); }
};

// Answers 202 on every connection except the ones told to stall, which read the client's hello
// and never answer it, as a path that died after the TCP handshake does.
class StalledTlsRelay final : public QTcpServer {
  public:
    explicit StalledTlsRelay(Identity identity) : identity_(std::move(identity)) {
        ipv6_.accept = [this](qintptr descriptor) { incomingConnection(descriptor); };
        for (int attempt = 0; attempt < 8; ++attempt) {
            if (!listen(QHostAddress::LocalHost))
                break;
            if (listenIpv6())
                return;
            close();
        }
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
    // False when the port is taken on ::1, so the caller picks another.
    bool listenIpv6() {
#ifdef Q_OS_WIN
        // "localhost" is ::1 as well as 127.0.0.1, and Windows takes two seconds to say a port
        // is closed, longer than these tests' request deadline. So ::1 answers on the one port.
        // Without an IPv6 loopback "localhost" is 127.0.0.1 alone.
        return ipv6_.listen(QHostAddress::LocalHostIPv6, serverPort()) ||
               ipv6_.serverError() != QAbstractSocket::AddressInUseError;
#else
        // A closed ::1 is refused at once here, so the relay stays on 127.0.0.1.
        return true;
#endif
    }

    Identity identity_;
    ForwardingServer ipv6_;
    QHash<QSslSocket*, QByteArray> buffer_;
};

// The macOS app and its engine ship with Secure Transport alone. A Qt that also has OpenSSL would
// choose that one, so these tests choose the backend that ships. Call before any other TLS use.
inline void useShippedTlsBackend() {
#ifdef Q_OS_MACOS
    if (!QSslSocket::setActiveBackend(QStringLiteral("securetransport")))
        qFatal("Qt has no Secure Transport backend");
#endif
    qInfo().noquote() << "TLS backend:" << QSslSocket::activeBackend() << "of"
                      << QSslSocket::availableBackends().join(QStringLiteral(", "));
}

// Lets every client in this process trust the identity, as the relay's CA would be.
inline void trust(const Identity& identity) {
    QSslConfiguration configuration = QSslConfiguration::defaultConfiguration();
    configuration.addCaCertificate(identity.certificate);
    QSslConfiguration::setDefaultConfiguration(configuration);
}
} // namespace faifocode::testing
