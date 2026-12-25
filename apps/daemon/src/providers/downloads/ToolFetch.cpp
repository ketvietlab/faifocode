#include "providers/downloads/ToolFetch.h"

#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslSocket>
#include <QStorageInfo>
#include <QTimer>

namespace faifocode::daemon::downloads {

QString failureCode(const Failure failure) {
    switch (failure) {
    case Failure::None:
        return {};
    case Failure::NotEnabled:
        return QStringLiteral("not_enabled");
    case Failure::NoConsent:
        return QStringLiteral("not_installed");
    case Failure::Node:
        return QStringLiteral("node_required");
    case Failure::Held:
        return QStringLiteral("held_for_update");
    case Failure::Network:
        return QStringLiteral("network");
    case Failure::Gone:
        return QStringLiteral("file_gone");
    case Failure::Mismatch:
        return QStringLiteral("mismatch");
    case Failure::DiskSpace:
        return QStringLiteral("disk_space");
    case Failure::Archive:
        return QStringLiteral("archive");
    case Failure::Version:
        return QStringLiteral("version");
    case Failure::Blocked:
        return QStringLiteral("blocked");
    case Failure::NoExec:
        return QStringLiteral("noexec");
    case Failure::Disappeared:
        return QStringLiteral("disappeared");
    case Failure::Unsupported:
        return QStringLiteral("unsupported");
    case Failure::Io:
        return QStringLiteral("io");
    }
    return QStringLiteral("io");
}

Failure failureFromCode(const QString& code) {
    for (int value = 0; value <= static_cast<int>(Failure::Io); ++value) {
        if (failureCode(static_cast<Failure>(value)) == code)
            return static_cast<Failure>(value);
    }
    return Failure::Io;
}

QNetworkProxy proxyFor(const QUrl& url) {
    QString configured = qEnvironmentVariable("HTTPS_PROXY", qEnvironmentVariable("https_proxy"));
    const QString exempt = qEnvironmentVariable("NO_PROXY", qEnvironmentVariable("no_proxy"));
    for (QString host : exempt.split(u',', Qt::SkipEmptyParts)) {
        host = host.trimmed();
        while (host.startsWith(u'.') || host.startsWith(u'*'))
            host.remove(0, 1);
        if (url.host() == host || url.host().endsWith(u'.' + host) || exempt.trimmed() == u"*")
            return QNetworkProxy(QNetworkProxy::NoProxy);
    }
    // Loopback is never sent to a proxy.
    if (url.host() == QStringLiteral("127.0.0.1") || url.host() == QStringLiteral("localhost"))
        return QNetworkProxy(QNetworkProxy::NoProxy);
    if (!configured.isEmpty()) {
        if (!configured.contains(QStringLiteral("://")))
            configured.prepend(QStringLiteral("http://"));
        const QUrl proxy(configured);
        return QNetworkProxy(QNetworkProxy::HttpProxy, proxy.host(),
                             static_cast<quint16>(proxy.port(80)), proxy.userName(),
                             proxy.password());
    }
    const auto system = QNetworkProxyFactory::systemProxyForQuery(QNetworkProxyQuery(url));
    return system.isEmpty() ? QNetworkProxy(QNetworkProxy::NoProxy) : system.first();
}

ToolFetch::ToolFetch(QObject* parent) : QObject(parent) {}

ToolFetch::~ToolFetch() { stop(); }

void ToolFetch::start(const QUrl& url, const QString& partPath, const qint64 size) {
    url_ = url;
    size_ = size;
    headersRead_ = false;
    file_.setFileName(partPath);
    if (file_.size() > size)
        file_.remove();
    offset_ = file_.size();
    if (!file_.open(QIODevice::WriteOnly | QIODevice::Append)) {
        finish(Failure::Io,
               QStringLiteral("cannot write the download: %1").arg(file_.errorString()));
        return;
    }
    if (offset_ == size) {
        // Queued, so a caller sees the result after start() returns, as for a real download.
        QTimer::singleShot(0, this, [this] { finish(Failure::None, {}); });
        return;
    }
    if (url.scheme() == QStringLiteral("https") && !QSslSocket::supportsSsl()) {
        finish(Failure::Network, QStringLiteral("TLS is unavailable in this FaifoEngine"));
        return;
    }
    const QNetworkProxy proxy = proxyFor(url);
    proxyText_ =
        proxy.type() == QNetworkProxy::NoProxy
            ? QString()
            : QStringLiteral(" (through proxy %1:%2)").arg(proxy.hostName()).arg(proxy.port());
    network_.setProxy(proxy);
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    // The bytes must be those of the listed file, not a recompressed copy.
    request.setRawHeader("Accept-Encoding", "identity");
    if (offset_ > 0)
        request.setRawHeader("Range", "bytes=" + QByteArray::number(offset_) + "-");
    request.setTransferTimeout(timeoutMs_);
    reply_ = network_.get(request);
    connect(reply_, &QNetworkReply::readyRead, this, &ToolFetch::readData);
    connect(reply_, &QNetworkReply::finished, this, &ToolFetch::complete);
}

void ToolFetch::stop() {
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_.clear();
    }
    file_.close();
}

void ToolFetch::readHeaders() {
    if (headersRead_ || !reply_)
        return;
    const int status = reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status != 200 && status != 206)
        return;
    headersRead_ = true;
    // A server that ignores the range sends the whole file again.
    if (offset_ > 0 && status == 200) {
        offset_ = 0;
        file_.resize(0);
    } else if (status == 206 && !reply_->rawHeader("Content-Range")
                                     .startsWith("bytes " + QByteArray::number(offset_) + "-")) {
        file_.remove();
        finish(Failure::Network, QStringLiteral("the server resumed at another place"));
    }
}

void ToolFetch::readData() {
    readHeaders();
    if (!reply_ || !headersRead_)
        return;
    const QByteArray data = reply_->readAll();
    if (file_.size() + data.size() > size_) {
        file_.remove();
        finish(Failure::Mismatch, QStringLiteral("the server sent more than the listed size"));
        return;
    }
    if (file_.write(data) != data.size() || !file_.flush()) {
        const bool full = QStorageInfo(QFileInfo(file_).absolutePath()).bytesAvailable() < 1 << 20;
        const QString reason = file_.errorString();
        file_.remove();
        finish(full ? Failure::DiskSpace : Failure::Io,
               QStringLiteral("cannot write the download: %1").arg(reason));
        return;
    }
    emit progressed(file_.size());
}

void ToolFetch::complete() {
    if (!reply_)
        return;
    readData();
    if (!reply_)
        return;
    const int status = reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 404 || status == 410) {
        finish(Failure::Gone, QStringLiteral("%1 no longer has the listed file (HTTP %2)")
                                  .arg(url_.host())
                                  .arg(status));
        return;
    }
    if (status == 416) {
        file_.remove();
        finish(Failure::Network, QStringLiteral("the partial download cannot be resumed"));
        return;
    }
    if (reply_->error() != QNetworkReply::NoError) {
        finish(Failure::Network, QStringLiteral("the download from %1 failed: %2%3")
                                     .arg(url_.host(), reply_->errorString(), proxyText_));
        return;
    }
    if (file_.size() != size_) {
        finish(Failure::Network,
               QStringLiteral("the download from %1 was cut short%2").arg(url_.host(), proxyText_));
        return;
    }
    finish(Failure::None, {});
}

void ToolFetch::finish(const Failure failure, const QString& message) {
    stop();
    emit finished({failure, message});
}

} // namespace faifocode::daemon::downloads
