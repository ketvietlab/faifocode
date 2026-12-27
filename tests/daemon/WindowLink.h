#pragma once

// A window's connection to a real daemon, as it is over SSH: it can stand still and move again.

#include "ipc/LocalIpcServer.h"
#include "protocol/DaemonProtocol.h"

#include <QByteArray>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QTimer>
#include <QUuid>
#include <QtEndian>

namespace faifocode::daemon::window_link {

inline const QByteArray token(43, 'k');

inline bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

inline QString endpoint() {
    const QString name = "fc-" + QUuid::createUuid().toString(QUuid::Id128).left(12);
#ifdef Q_OS_WIN
    return name;
#else
    return QDir::temp().filePath(name);
#endif
}

// The way from the window to the machine, as an SSH connection is. It can keep the answers or the
// requests back while it stays open; they arrive when it moves again.
class Link final {
  public:
    bool open(const QString& daemon) {
        QObject::connect(&server_, &QLocalServer::newConnection, &server_, [this, daemon] {
            window_ = server_.nextPendingConnection();
            machine_ = new QLocalSocket(window_);
            for (QLocalSocket* end : {window_.data(), machine_.data()}) {
                end->setReadBufferSize(4096); // The rest stays with the sender.
                QObject::connect(end, &QLocalSocket::readyRead, &server_, [this] { move(); });
                QObject::connect(end, &QLocalSocket::bytesWritten, &server_, [this] { move(); });
            }
            QObject::connect(machine_, &QLocalSocket::connected, &server_, [this] { move(); });
            QObject::connect(machine_, &QLocalSocket::disconnected, window_,
                             &QLocalSocket::disconnectFromServer);
            QObject::connect(window_, &QLocalSocket::disconnected, window_, &QObject::deleteLater);
            machine_->connectToServer(daemon);
        });
        return server_.listen(endpoint());
    }
    [[nodiscard]] QString name() const { return server_.fullServerName(); }

    void holdAnswers(const bool hold) {
        answersHeld_ = hold;
        move();
    }
    void holdRequests(const bool hold) {
        requestsHeld_ = hold;
        move();
    }

  private:
    void move() {
        if (!window_ || !machine_ || machine_->state() != QLocalSocket::ConnectedState)
            return;
        if (!requestsHeld_)
            pass(*window_, *machine_);
        if (!answersHeld_)
            pass(*machine_, *window_);
    }
    static void pass(QLocalSocket& from, QLocalSocket& to) {
        while (from.bytesAvailable() > 0 && to.bytesToWrite() < 64 * 1024)
            to.write(from.read(4096));
    }

    QLocalServer server_;
    QPointer<QLocalSocket> window_;
    QPointer<QLocalSocket> machine_;
    bool answersHeld_{false};
    bool requestsHeld_{false};
};

// A window's own socket, for what DaemonClient does not do: it sends a request in parts, says
// nothing about its patience as older apps do, or leaves the answers unread.
class PlainWindow final {
  public:
    explicit PlainWindow(const LocalIpcServer& server) {
        socket.setReadBufferSize(1024); // What is not read stays with the daemon.
        socket.connectToServer(server.fullServerName());
        connected = socket.waitForConnected();
        send("daemon.hello", {{"token", QString::fromUtf8(token)}, {"client_id", "window-1"}});
    }

    static QByteArray frame(const QString& id, const QString& type, const QJsonObject& payload) {
        return protocol::encodeFrame({{"protocol_version", protocol::currentVersion},
                                      {"message_id", id},
                                      {"message_type", type},
                                      {"sent_at", protocol::timestamp()},
                                      {"payload", payload}});
    }
    QString send(const QString& type, const QJsonObject& payload) {
        const QString id = QUuid::createUuid().toString();
        socket.write(frame(id, type, payload));
        return id;
    }

    // Reads from now on, until request `id` is answered. It reads as the bytes come: macOS passes
    // 8 KiB at a time, and qWaitFor() would sleep after each of them.
    bool answered(const QString& id) {
        QEventLoop loop;
        const auto readMore = [&] {
            read();
            if (answers.contains(id))
                loop.quit();
        };
        QObject::connect(&socket, &QLocalSocket::readyRead, &loop, readMore);
        QTimer::singleShot(20'000, &loop, &QEventLoop::quit);
        socket.setReadBufferSize(0);
        read();
        if (!answers.contains(id))
            loop.exec();
        return answers.contains(id);
    }
    QString error(const QString& id) const {
        return answers.value(id).value("error_code").toString();
    }

    QLocalSocket socket;
    QHash<QString, QJsonObject> answers;
    qint64 clock{-1}; // The daemon's, in the last answer.
    bool connected{false};

  private:
    void read() {
        buffer_ += socket.readAll();
        while (buffer_.size() >= 4) {
            const auto length = qsizetype(qFromBigEndian<quint32>(buffer_.constData()));
            if (buffer_.size() - 4 < length)
                break;
            const auto answer = QJsonDocument::fromJson(buffer_.mid(4, length)).object();
            answers.insert(answer.value("correlation_id").toString(),
                           answer.value("payload").toObject());
            clock = answer.value("clock_ms").toInteger(-1);
            buffer_.remove(0, 4 + length);
        }
    }

    QByteArray buffer_;
};

inline QJsonObject within(QJsonObject payload, const int timeoutMs) {
    payload.insert("timeout_ms", timeoutMs);
    return payload;
}

} // namespace faifocode::daemon::window_link
