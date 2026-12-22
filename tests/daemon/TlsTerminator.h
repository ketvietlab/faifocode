#pragma once
// A loopback TLS server that selects an ALPN protocol, for clients on Secure Transport. Secure
// Transport does not select one as a server, so a QSslServer on it never offers h2 and cannot
// stand in for a relay that does. This one speaks TLS with OpenSSL itself, whatever backend Qt
// uses, and passes the plain bytes to and from a server on `upstream`.
#include "cloud-privacy/StalledTlsRelay.h"
#include <memory>
#include <openssl/ssl.h>

namespace faifocode::testing {

class TlsTerminator final : public QTcpServer {
  public:
    TlsTerminator(const Identity& identity, const QList<QByteArray>& alpn, quint16 upstream,
                  QObject* parent = nullptr)
        : QTcpServer(parent), context_(SSL_CTX_new(TLS_server_method()), SSL_CTX_free),
          upstream_(upstream) {
        for (const QByteArray& protocol : alpn)
            protocols_ += char(protocol.size()) + protocol;
        const QByteArray certificatePem = identity.certificate.toPem();
        const QByteArray keyPem = identity.key.toPem();
        BIO* certificateBytes = BIO_new_mem_buf(certificatePem.constData(), -1);
        BIO* keyBytes = BIO_new_mem_buf(keyPem.constData(), -1);
        X509* certificate = PEM_read_bio_X509(certificateBytes, nullptr, nullptr, nullptr);
        EVP_PKEY* key = PEM_read_bio_PrivateKey(keyBytes, nullptr, nullptr, nullptr);
        if (SSL_CTX_use_certificate(context_.get(), certificate) != 1 ||
            SSL_CTX_use_PrivateKey(context_.get(), key) != 1)
            qFatal("The TLS terminator did not accept its identity");
        X509_free(certificate);
        EVP_PKEY_free(key);
        BIO_free(certificateBytes);
        BIO_free(keyBytes);
        SSL_CTX_set_alpn_select_cb(context_.get(), &TlsTerminator::select, &protocols_);
        if (!listen(QHostAddress::LocalHost))
            qFatal("The TLS terminator did not listen");
    }

  protected:
    void incomingConnection(qintptr descriptor) override {
        new Connection(SSL_new(context_.get()), descriptor, upstream_, this);
    }

  private:
    class Connection final : public QObject {
      public:
        Connection(SSL* ssl, qintptr descriptor, quint16 upstream, QObject* parent)
            : QObject(parent), ssl_(ssl, SSL_free), received_(BIO_new(BIO_s_mem())),
              toSend_(BIO_new(BIO_s_mem())), client_(new QTcpSocket(this)),
              plain_(new QTcpSocket(this)) {
            SSL_set_bio(ssl, received_, toSend_); // The SSL owns both.
            SSL_set_accept_state(ssl);
            client_->setSocketDescriptor(descriptor);
            plain_->connectToHost(QHostAddress::LocalHost, upstream);
            connect(client_, &QTcpSocket::readyRead, this, [this] {
                const QByteArray bytes = client_->readAll();
                BIO_write(received_, bytes.constData(), int(bytes.size()));
                pump();
            });
            connect(plain_, &QTcpSocket::readyRead, this, [this] {
                answer_ += plain_->readAll();
                pump();
            });
            connect(plain_, &QTcpSocket::disconnected, client_, &QTcpSocket::disconnectFromHost);
            connect(client_, &QTcpSocket::disconnected, this, &QObject::deleteLater);
        }

      private:
        void pump() {
            const int handshake = SSL_do_handshake(ssl_.get());
            if (handshake == 1) {
                char bytes[16384];
                for (int size = 0; (size = SSL_read(ssl_.get(), bytes, sizeof bytes)) > 0;)
                    plain_->write(bytes, size);
                if (!answer_.isEmpty())
                    SSL_write(ssl_.get(), answer_.constData(), int(answer_.size()));
                answer_.clear();
            }
            QByteArray out(int(BIO_ctrl_pending(toSend_)), Qt::Uninitialized);
            if (!out.isEmpty() && BIO_read(toSend_, out.data(), int(out.size())) > 0)
                client_->write(out);
            if (handshake != 1 && SSL_get_error(ssl_.get(), handshake) != SSL_ERROR_WANT_READ)
                client_->disconnectFromHost();
        }

        std::unique_ptr<SSL, decltype(&SSL_free)> ssl_;
        BIO* received_;
        BIO* toSend_;
        QTcpSocket* client_;
        QTcpSocket* plain_;
        QByteArray answer_;
    };

    // The server's order decides, as a relay's does.
    static int select(SSL*, const unsigned char** out, unsigned char* outSize,
                      const unsigned char* offered, unsigned int offeredSize, void* protocols) {
        const auto& own = *static_cast<QByteArray*>(protocols);
        unsigned char* chosen = nullptr;
        if (SSL_select_next_proto(
                &chosen, outSize, reinterpret_cast<const unsigned char*>(own.constData()),
                unsigned(own.size()), offered, offeredSize) != OPENSSL_NPN_NEGOTIATED)
            return SSL_TLSEXT_ERR_NOACK;
        *out = chosen;
        return SSL_TLSEXT_ERR_OK;
    }

    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context_;
    QByteArray protocols_;
    quint16 upstream_;
};

} // namespace faifocode::testing
