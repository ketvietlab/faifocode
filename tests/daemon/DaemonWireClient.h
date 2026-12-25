#pragma once

// A bare client of the engine's local socket, for tests that drive it frame by frame.
#include "protocol/DaemonProtocol.h"

#include <QJsonDocument>
#include <QLocalSocket>
#include <QtTest>

namespace daemon_wire {

using namespace faifocode::daemon;

inline QJsonObject request(const QString& type, const QString& id,
                           const QJsonObject& payload = {}) {
    return {{QStringLiteral("protocol_version"), protocol::currentVersion},
            {QStringLiteral("message_id"), id},
            {QStringLiteral("message_type"), type},
            {QStringLiteral("sent_at"), protocol::timestamp()},
            {QStringLiteral("payload"), payload}};
}

class WireClient final : public QObject {
  public:
    explicit WireClient(QObject* parent = nullptr) : QObject(parent) {
        connect(&socket_, &QLocalSocket::readyRead, this, [this] { readFrames(); });
    }

    void connectTo(const QString& endpoint) { socket_.connectToServer(endpoint); }

    void send(const QJsonObject& envelope) {
        socket_.write(protocol::encodeFrame(envelope));
        socket_.flush();
    }

    [[nodiscard]] bool hasResponse(const QString& correlationId) const {
        for (const QJsonObject& message : messages_) {
            if (message.value(QStringLiteral("correlation_id")).toString() == correlationId) {
                return true;
            }
        }
        return false;
    }

    QJsonObject takeResponse(const QString& correlationId) {
        for (qsizetype index = 0; index < messages_.size(); ++index) {
            if (messages_.at(index).value(QStringLiteral("correlation_id")).toString() ==
                correlationId) {
                return messages_.takeAt(index);
            }
        }
        return {};
    }

    QLocalSocket socket_;

  private:
    void readFrames() {
        buffer_.append(socket_.readAll());
        while (true) {
            if (expected_ == 0) {
                if (buffer_.size() < 4) {
                    return;
                }
                expected_ = (static_cast<quint32>(static_cast<uchar>(buffer_[0])) << 24U) |
                            (static_cast<quint32>(static_cast<uchar>(buffer_[1])) << 16U) |
                            (static_cast<quint32>(static_cast<uchar>(buffer_[2])) << 8U) |
                            static_cast<quint32>(static_cast<uchar>(buffer_[3]));
                buffer_.remove(0, 4);
            }
            if (buffer_.size() < static_cast<qsizetype>(expected_)) {
                return;
            }
            const QJsonDocument document = QJsonDocument::fromJson(buffer_.left(expected_));
            buffer_.remove(0, expected_);
            expected_ = 0;
            if (document.isObject()) {
                messages_.append(document.object());
            }
        }
    }

    QByteArray buffer_;
    quint32 expected_{0};
    QList<QJsonObject> messages_;
};

inline void authenticate(WireClient& client, const QString& endpoint, const QByteArray& token) {
    client.connectTo(endpoint);
    QTRY_COMPARE_WITH_TIMEOUT(client.socket_.state(), QLocalSocket::ConnectedState, 1000);
    client.send(request(QStringLiteral("daemon.hello"), QStringLiteral("hello"),
                        {{QStringLiteral("token"), QString::fromUtf8(token)},
                         {QStringLiteral("client_id"), QStringLiteral("wire-test")}}));
    QTRY_VERIFY_WITH_TIMEOUT(client.hasResponse(QStringLiteral("hello")), 1000);
}

} // namespace daemon_wire
