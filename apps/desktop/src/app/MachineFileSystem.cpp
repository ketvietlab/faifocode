#include "app/MachineFileSystem.h"

#include "DaemonClient.h"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>

#include <memory>
#include <utility>

namespace faifocode {
namespace {

// The whole transfer of one file; each request has DaemonClient's own limit as well.
constexpr qint64 transferMilliseconds = 120'000;

QByteArray digest(const QByteArray& bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}

} // namespace

MachineFileSystem::MachineFileSystem(remote::DaemonClient* daemon, QString machineName,
                                     QObject* parent)
    : MachineFileSystem(
          [client = QPointer(daemon), machineName](const QString& type, const QJsonObject& payload,
                                                   const Reply& reply) {
              if (client)
                  client->call(type, payload, {}, -1, reply);
              else
                  reply({}, tr("%1 is not connected.").arg(machineName));
          },
          [client = QPointer(daemon)](const QString& feature) {
              return client && client->hasFeature(feature);
          },
          machineName, parent) {
    daemon_ = daemon;
}

MachineFileSystem::MachineFileSystem(Call call, HasFeature hasFeature, QString machineName,
                                     QObject* parent)
    : WorkspaceFileSystem(parent), call_(std::move(call)), hasFeature_(std::move(hasFeature)),
      machineName_(std::move(machineName)) {}

bool MachineFileSystem::hasParts() const { return hasFeature_(QStringLiteral("fs.parts/1")); }

QString MachineFileSystem::tooLarge() const {
    if (hasParts())
        return tr("Files larger than %1 MiB do not open or save on a Linux machine.")
            .arg(partsLimitBytes / (1024 * 1024));
    return tr("Files larger than %1 KiB need a newer FaifoEngine on %2. Update it to open and "
              "save them.")
        .arg(partBytes / 1024)
        .arg(machineName_);
}

bool MachineFileSystem::supportedBy(const remote::DaemonClient* daemon) {
    return daemon != nullptr && daemon->hasFeature(QStringLiteral("fs/1"));
}

void MachineFileSystem::list(const QString& directory, QObject* context, ListCallback callback) {
    call_(QStringLiteral("fs.list"), {{"path", directory}},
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
    if (hasParts())
        return readParts(path);
    QString error;
    const QPointer<MachineFileSystem> self(this);
    const auto reply = request(QStringLiteral("fs.read"), {{"path", path}}, &error);
    if (!self)
        return {false, error, {}, {}};
    if (reply.value("error_code") == "too_large")
        error = tooLarge();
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
        return {false, tooLarge(), {}};
    if (bytes.size() > partBytes)
        return writeParts(path, bytes, expectedSha256, createOnly);
    QJsonObject payload{{"path", path},
                        {"content_base64", QString::fromLatin1(bytes.toBase64())},
                        {"create_only", createOnly}};
    if (!expectedSha256.isEmpty())
        payload.insert("expected_sha256", QString::fromLatin1(expectedSha256));
    return changed(QStringLiteral("fs.write"), payload, path);
}

WorkspaceFileSystem::ReadResult MachineFileSystem::sample(const QString& path) {
    if (!hasParts())
        return read(path);
    QString error;
    const auto reply = request(QStringLiteral("fs.read_part"),
                               {{"path", path}, {"offset", 0}, {"length", 8 * 1024}}, &error);
    if (!error.isEmpty())
        return {false, error, {}, {}};
    return {
        true, {}, QByteArray::fromBase64(reply.value("content_base64").toString().toLatin1()), {}};
}

WorkspaceFileSystem::ReadResult MachineFileSystem::readParts(const QString& path) {
    QElapsedTimer elapsed;
    elapsed.start();
    QByteArray bytes;
    QJsonObject part{{"path", path}, {"offset", 0}};
    const QPointer<MachineFileSystem> self(this);
    for (;;) {
        QString error;
        const auto reply = request(QStringLiteral("fs.read_part"), part, &error);
        if (!self || !error.isEmpty())
            return {false, error, {}, {}};
        const auto received =
            QByteArray::fromBase64(reply.value("content_base64").toString().toLatin1());
        const qint64 size = reply.value("size").toInteger(-1);
        const bool last = reply.value("eof").toBool();
        bytes.append(received);
        if (reply.value("offset").toInteger(-1) != bytes.size() - received.size() || size < 0 ||
            size > partsLimitBytes || bytes.size() > size || last != (bytes.size() == size) ||
            (received.isEmpty() && !last))
            return {false, tr("%1 sent an incomplete file.").arg(machineName_), {}, {}};
        if (last)
            break;
        if (elapsed.hasExpired(transferMilliseconds))
            return {false,
                    tr("The connection to %1 is too slow for this file.").arg(machineName_),
                    {},
                    {}};
        part.insert("offset", bytes.size());
        // The daemon refuses the next part when the file changed since this one.
        part.insert("revision", reply.value("revision").toString());
    }
    emit fileUsed();
    return {true, {}, bytes, digest(bytes)};
}

WorkspaceFileSystem::Result MachineFileSystem::writeParts(const QString& path,
                                                          const QByteArray& bytes,
                                                          const QByteArray& expectedSha256,
                                                          const bool createOnly) {
    QElapsedTimer elapsed;
    elapsed.start();
    QJsonObject begin{{"path", path},
                      {"size", bytes.size()},
                      {"sha256", QString::fromLatin1(digest(bytes))},
                      {"create_only", createOnly}};
    if (!expectedSha256.isEmpty())
        begin.insert("expected_sha256", QString::fromLatin1(expectedSha256));
    QString error;
    const auto upload = request(QStringLiteral("fs.write_begin"), begin, &error);
    if (!error.isEmpty())
        return {false, error, {}};
    const QJsonObject target{{"path", path}, {"upload_id", upload.value("upload_id")}};
    // The daemon keeps the parts in memory, so the file is untouched until the commit.
    for (qint64 offset = 0; offset < bytes.size(); offset += partBytes) {
        QJsonObject part = target;
        part.insert("offset", offset);
        part.insert("content_base64",
                    QString::fromLatin1(
                        bytes.sliced(offset, qMin(partBytes, bytes.size() - offset)).toBase64()));
        request(QStringLiteral("fs.write_part"), part, &error);
        if (error.isEmpty() && elapsed.hasExpired(transferMilliseconds))
            error = tr("The connection to %1 is too slow for this file.").arg(machineName_);
        if (!error.isEmpty()) {
            // Without a wait: a lost connection must not hold the editor, and the daemon drops
            // an abandoned upload by itself.
            call_(QStringLiteral("fs.write_abort"), target,
                  [](const QJsonObject&, const QString&) {});
            return {false, error, {}};
        }
    }
    return changed(QStringLiteral("fs.write_commit"), target, path);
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
    struct Wait final {
        bool done{false};
        QJsonObject reply;
        QString error;
        QPointer<QEventLoop> loop;
    };
    // The window may close while this waits, and these files go with it.
    const QString machineName = machineName_;
    const auto wait = std::make_shared<Wait>();
    call_(type, payload, [wait](const QJsonObject& reply, const QString& failure) {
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
        if (daemon_)
            connect(daemon_, &QObject::destroyed, &loop, &QEventLoop::quit);
        connect(this, &QObject::destroyed, &loop, &QEventLoop::quit);
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    }
    if (!wait->done) {
        *error = tr("%1 is not connected.").arg(machineName);
        return {};
    }
    *error = wait->error;
    return wait->reply;
}

} // namespace faifocode
