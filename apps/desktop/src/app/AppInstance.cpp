#include "app/AppInstance.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace faifocode {
namespace {

// One JSON line: a long selection in a file manager fits, an endless stream does not.
constexpr qint64 maximumRequestBytes = 1024 * 1024;
constexpr int requestLifetimeMs = 5'000;
constexpr int retryMs = 50;

} // namespace

AppInstance::AppInstance(QString directory, const QString& key, QObject* parent) : QObject(parent) {
    // A relative path would be another file in every working directory.
    if (!QDir::isAbsolutePath(directory))
        return;
    // Short: a socket's whole path has about 100 characters, and the data directory is long.
    const QString name =
        QStringLiteral("app-") +
        QString::fromLatin1(
            QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
    const QDir runtime(directory);
    lockPath_ = runtime.filePath(name + QStringLiteral(".lock"));
    socketPath_ = runtime.filePath(name + QStringLiteral(".sock"));
}

AppInstance::~AppInstance() {
    server_.close();
    // The lock file stays: removing it would let two processes lock two different files.
    releaseLock();
}

AppInstance::Role AppInstance::start(const LaunchRequest& request, const int answerTimeoutMs) {
    if (lockPath_.isEmpty())
        return Role::Unavailable;
    // Close-on-exec: a terminal or an agent the app started must not keep the lock.
    lock_ = ::open(QFile::encodeName(lockPath_).constData(),
                   O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (lock_ < 0)
        return Role::Unavailable;
    // The lock is asked for again after every attempt: a process that was starting or quitting
    // may end while this one waits, and this one is then the app.
    const QDeadlineTimer deadline(answerTimeoutMs);
    while (::flock(lock_, LOCK_EX | LOCK_NB) != 0) {
        const int error = errno;
        if (error == EINTR)
            continue;
        const bool held = error == EWOULDBLOCK;
        const bool answered = held && forward(request, deadline);
        if (!held || answered || deadline.hasExpired()) {
            releaseLock();
            return !held ? Role::Unavailable : answered ? Role::Forwarded : Role::NotResponding;
        }
        QThread::msleep(retryMs);
    }
    // Holding the lock, whatever is at the socket's path belongs to a process that is gone.
    QLocalServer::removeServer(socketPath_);
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    if (!server_.listen(socketPath_)) {
        // Keeping the lock would refuse every later launch, with no way to reach this app.
        qWarning("FaifoCode cannot listen for later launches: %s",
                 qPrintable(server_.errorString()));
        releaseLock();
        return Role::Unavailable;
    }
    return Role::Primary;
}

void AppInstance::releaseLock() {
    if (lock_ >= 0)
        ::close(lock_);
    lock_ = -1;
}

void AppInstance::setHandler(std::function<void(const LaunchRequest&)> handler) {
    handler_ = std::move(handler);
    connect(&server_, &QLocalServer::newConnection, this, &AppInstance::acceptRequests,
            Qt::UniqueConnection);
    acceptRequests();
}

QString AppInstance::currentKey() {
    const QString wayland = qEnvironmentVariable("WAYLAND_DISPLAY");
    return QStringList{QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation),
                       QSettings().fileName(),
                       wayland.isEmpty() ? qEnvironmentVariable("DISPLAY") : wayland}
        .join(QLatin1Char('\n'));
}

QStringList AppInstance::existingPaths(const QStringList& arguments) {
    QStringList paths;
    for (const auto& argument : arguments) {
        const QFileInfo file(argument);
        if (!argument.isEmpty() && (file.isFile() || file.isDir()))
            paths.append(file.absoluteFilePath());
    }
    return paths;
}

QString AppInstance::directory(const QString& runtime, const QString& data) {
    if (QDir::isAbsolutePath(runtime) && QFileInfo(runtime).isDir())
        return runtime;
    return QDir::isAbsolutePath(data) && QDir().mkpath(data) ? data : QString();
}

bool AppInstance::forward(const LaunchRequest& request, const QDeadlineTimer& deadline) const {
    QLocalSocket socket;
    // Refused while the first process holds the lock but does not listen yet, or any more.
    socket.connectToServer(socketPath_);
    if (!socket.waitForConnected(static_cast<int>(deadline.remainingTime())))
        return false;
    const QJsonObject message{{"paths", QJsonArray::fromStringList(request.paths)},
                              {"activationToken", request.activationToken}};
    socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    while (!socket.canReadLine()) {
        if (!socket.waitForReadyRead(static_cast<int>(deadline.remainingTime())))
            return false;
    }
    return socket.readLine() == "ok\n";
}

void AppInstance::acceptRequests() {
    while (auto* socket = server_.nextPendingConnection()) {
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        QTimer::singleShot(requestLifetimeMs, socket, &QObject::deleteLater);
        socket->setReadBufferSize(maximumRequestBytes + 1);
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] { read(socket); });
        read(socket);
    }
}

void AppInstance::read(QLocalSocket* socket) {
    if (!socket->canReadLine()) {
        if (socket->bytesAvailable() > maximumRequestBytes)
            socket->abort();
        return;
    }
    // One request per connection.
    disconnect(socket, &QLocalSocket::readyRead, this, nullptr);
    const auto document = QJsonDocument::fromJson(socket->readLine());
    if (!document.isObject()) {
        socket->abort();
        return;
    }
    LaunchRequest request;
    for (const auto& path : document.object().value(QLatin1String("paths")).toArray()) {
        if (QDir::isAbsolutePath(path.toString()))
            request.paths.append(path.toString());
    }
    request.activationToken = document.object().value(QLatin1String("activationToken")).toString();
    // Answered before opening: a folder can take longer than the launcher waits.
    socket->write("ok\n");
    socket->flush();
    socket->disconnectFromServer();
    if (handler_)
        handler_(request);
}

} // namespace faifocode
