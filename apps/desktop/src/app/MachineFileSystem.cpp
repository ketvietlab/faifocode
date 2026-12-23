#include "app/MachineFileSystem.h"

#include "DaemonClient.h"
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>

#include <memory>
#include <utility>

namespace faifocode {

MachineFileSystem::MachineFileSystem(remote::DaemonClient* daemon, QString machineName,
                                     QObject* parent)
    : WorkspaceFileSystem(parent), daemon_(daemon), machineName_(std::move(machineName)) {}

bool MachineFileSystem::supportedBy(const remote::DaemonClient* daemon) {
    return daemon != nullptr && daemon->hasFeature(QStringLiteral("fs/1"));
}

void MachineFileSystem::list(const QString& directory, QObject* context, ListCallback callback) {
    if (!daemon_) {
        callback({false, tr("%1 is not connected.").arg(machineName_), {}});
        return;
    }
    daemon_->call(QStringLiteral("fs.list"), {{"path", directory}}, {}, -1,
                  [context = QPointer<QObject>(context),
                   callback = std::move(callback)](const QJsonObject& reply, const QString& error) {
                      if (!context)
                          return;
                      Listing listing{error.isEmpty(), error, {}};
                      for (const auto& value : reply.value("entries").toArray()) {
                          const auto entry = value.toObject();
                          listing.entries.append({entry.value("name").toString(),
                                                  entry.value("directory").toBool(),
                                                  entry.value("size").toInteger()});
                      }
                      callback(listing);
                  });
}

WorkspaceFileSystem::Status MachineFileSystem::stat(const QString& path) {
    QString error;
    const auto reply = request(QStringLiteral("fs.stat"), {{"path", path}}, &error);
    if (!error.isEmpty())
        return {false, error, false, false, 0, {}};
    return {true,
            {},
            reply.value("exists").toBool(),
            reply.value("directory").toBool(),
            reply.value("size").toInteger(),
            reply.value("sha256").toString().toLatin1()};
}

WorkspaceFileSystem::ReadResult MachineFileSystem::read(const QString& path) {
    QString error;
    const auto reply = request(QStringLiteral("fs.read"), {{"path", path}}, &error);
    if (!error.isEmpty())
        return {false, error, {}, {}};
    emit fileUsed();
    return {true,
            {},
            QByteArray::fromBase64(reply.value("content_base64").toString().toLatin1()),
            reply.value("sha256").toString().toLatin1()};
}

WorkspaceFileSystem::Result MachineFileSystem::write(const QString& path, const QByteArray& bytes,
                                                     const QByteArray& expectedSha256,
                                                     const bool createOnly) {
    if (bytes.size() > maximumFileBytes())
        return {false,
                tr("Files larger than %1 KiB do not save to a Linux machine yet.")
                    .arg(maximumFileBytes() / 1024),
                {}};
    QJsonObject payload{{"path", path},
                        {"content_base64", QString::fromLatin1(bytes.toBase64())},
                        {"create_only", createOnly}};
    if (!expectedSha256.isEmpty())
        payload.insert("expected_sha256", QString::fromLatin1(expectedSha256));
    return changed(QStringLiteral("fs.write"), payload, path);
}

WorkspaceFileSystem::Result MachineFileSystem::rename(const QString& from, const QString& to) {
    const auto result = changed(QStringLiteral("fs.rename"), {{"path", from}, {"to", to}}, from);
    if (result.ok && QFileInfo(from).path() != QFileInfo(to).path())
        emit directoryChanged(QFileInfo(to).path());
    return result;
}

WorkspaceFileSystem::Result MachineFileSystem::moveToTrash(const QString& path) {
    return changed(QStringLiteral("fs.remove"), {{"path", path}}, path);
}

WorkspaceFileSystem::Result MachineFileSystem::makeDirectory(const QString& path) {
    return changed(QStringLiteral("fs.mkdir"), {{"path", path}}, path);
}

void MachineFileSystem::showDirectories(const QStringList& directories) {
    emit directoriesShown(directories);
}

WorkspaceFileSystem::Result
MachineFileSystem::changed(const QString& type, const QJsonObject& payload, const QString& path) {
    QString error;
    const auto reply = request(type, payload, &error);
    if (!error.isEmpty())
        return {false, error, {}};
    emit directoryChanged(QFileInfo(path).path());
    emit entryChanged();
    emit fileUsed();
    return {true, {}, reply.value("sha256").toString().toLatin1()};
}

QJsonObject MachineFileSystem::request(const QString& type, const QJsonObject& payload,
                                       QString* error) {
    if (!daemon_) {
        *error = tr("%1 is not connected.").arg(machineName_);
        return {};
    }
    struct Wait final {
        bool done{false};
        QJsonObject reply;
        QString error;
        QPointer<QEventLoop> loop;
    };
    const auto wait = std::make_shared<Wait>();
    daemon_->call(type, payload, {}, -1, [wait](const QJsonObject& reply, const QString& failure) {
        wait->done = true;
        wait->reply = reply;
        wait->error = failure;
        if (wait->loop)
            wait->loop->quit();
    });
    if (!wait->done) {
        QEventLoop loop;
        wait->loop = &loop;
        // A client that goes away answers nothing; stop waiting for it.
        connect(daemon_, &QObject::destroyed, &loop, &QEventLoop::quit);
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
    if (!wait->done) {
        *error = tr("%1 is not connected.").arg(machineName_);
        return {};
    }
    *error = wait->error;
    return wait->reply;
}

} // namespace faifocode
