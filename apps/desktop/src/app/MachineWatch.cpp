#include "app/MachineWatch.h"

#include "DaemonClient.h"

#include <QJsonArray>

#include <utility>

namespace faifocode {

MachineWatch::MachineWatch(remote::DaemonClient* daemon, QObject* parent)
    : QObject(parent), daemon_(daemon) {
    // Expanding a folder or opening a file changes the set several times in a row.
    sendTimer_.setSingleShot(true);
    sendTimer_.setInterval(50);
    connect(&sendTimer_, &QTimer::timeout, this, &MachineWatch::send);
    retryTimer_.setSingleShot(true);
    retryTimer_.setInterval(retryMs);
    connect(&retryTimer_, &QTimer::timeout, this, &MachineWatch::send);
    if (daemon == nullptr)
        return;
    connect(daemon, &remote::DaemonClient::readyChanged, this, [this](const bool ready) {
        sent_ = {};
        held_ = false;
        reported_ = false;
        // Whatever happened while the connection was down was not reported. Reading waits until
        // the machine watches again, so a change made meanwhile is not missed or read twice.
        reread_ = ready && supportedBy(daemon_);
        if (!ready)
            return;
        if (reread_)
            sendTimer_.start();
        else
            emit everythingChanged();
    });
    connect(daemon, &remote::DaemonClient::noticeReceived, this, &MachineWatch::receive);
}

MachineWatch::~MachineWatch() {
    if (held_ && daemon_ && daemon_->isReady())
        daemon_->call(QStringLiteral("fs.unwatch"), {}, {}, -1, {});
}

bool MachineWatch::supportedBy(const remote::DaemonClient* daemon) {
    return daemon != nullptr && daemon->hasFeature(QStringLiteral("fs.watch/1"));
}

void MachineWatch::setDirectories(const QStringList& directories) {
    directories_ = directories;
    sendTimer_.start();
}

void MachineWatch::setFiles(const QStringList& files) {
    files_ = files;
    sendTimer_.start();
}

void MachineWatch::setAtlases(const QStringList& directories, const QStringList& files) {
    atlasDirectories_ = directories;
    atlasFiles_ = files;
    sendTimer_.start();
}

void MachineWatch::setCheckout(const QString& path) {
    checkout_ = path;
    sendTimer_.start();
}

void MachineWatch::send() {
    if (!daemon_ || !daemon_->isReady() || !supportedBy(daemon_))
        return;
    auto directories = directories_ + atlasDirectories_;
    auto files = files_ + atlasFiles_;
    directories.sort();
    directories.removeDuplicates();
    files.sort();
    files.removeDuplicates();
    const QJsonObject wanted{{"path", checkout_},
                             {"directories", QJsonArray::fromStringList(directories)},
                             {"files", QJsonArray::fromStringList(files)},
                             {"git", !checkout_.isEmpty()}};
    if (wanted == sent_)
        return;
    sent_ = wanted;
    held_ = true;
    const bool reread = std::exchange(reread_, false);
    auto type = QStringLiteral("fs.watch");
    auto request = wanted;
    if (reread)
        request.insert("reread", true);
    if (!remote::DaemonClient::fitsFrame(request)) {
        // Sending it would end the connection, again and again. What was watched before is
        // dropped too: a part of the window that still follows changes would mislead.
        type = QStringLiteral("fs.unwatch");
        request = {};
        reportUnavailable(tr("Too many folders or files are open to watch them all. Use Refresh "
                             "to see changes."));
    }
    daemon_->call(type, request, {}, -1,
                  [watch = QPointer<MachineWatch>(this), reread](const QJsonObject& reply,
                                                                 const QString& error) {
                      if (!watch)
                          return;
                      const bool refused = !reply.value("error_code").toString().isEmpty();
                      if (!error.isEmpty() && !refused) {
                          // No answer. A new connection asks again on its own; on this one the
                          // request may be lost, or only its reply, and asking twice is harmless.
                          watch->sent_ = {};
                          watch->reread_ = watch->reread_ || reread;
                          watch->retryTimer_.start();
                          return;
                      }
                      if (refused)
                          watch->reportUnavailable(error);
                      if (reread)
                          emit watch->everythingChanged();
                  });
}

void MachineWatch::receive(const QString& type, const QJsonObject& payload) {
    if (type == QStringLiteral("fs.watch.state")) {
        if (payload.value("path").toString() == checkout_ &&
            payload.value("state").toString() != QStringLiteral("watching"))
            reportUnavailable(payload.value("message").toString());
        return;
    }
    if (type != QStringLiteral("fs.changed"))
        return;
    if (payload.value("truncated").toBool()) {
        emit everythingChanged();
        emit gitChanged();
        return;
    }
    for (const auto& path : payload.value("directories").toArray())
        emit directoryChanged(path.toString());
    for (const auto& path : payload.value("files").toArray())
        emit fileChanged(path.toString());
    // A notice about the checkout shown before is late.
    if (payload.value("git").toBool() && payload.value("path").toString() == checkout_)
        emit gitChanged();
}

void MachineWatch::reportUnavailable(const QString& reason) {
    if (reported_)
        return;
    reported_ = true;
    emit unavailable(reason);
}

} // namespace faifocode
