#include "control/ControlV2Client.h"
#include "cloud/ControlEndpoint.h"
#include "control/RelayAccess.h"
#include "control/RelayEventFeed.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QUuid>
namespace faifocode::remote {
namespace {
QString storageNamespace(const QUrl& origin) {
    // Protocol constant: keeps the FaifoCode name after the FaifoCode rename (ADR 0141).
    return "dev.ketplus.remote.control." +
           QString::fromLatin1(
               QCryptographicHash::hash(origin.toEncoded(), QCryptographicHash::Sha256)
                   .toHex()
                   .left(24));
}
bool allowedOrigin(const QUrl& origin) {
    return origin.isValid() && !origin.host().isEmpty() && origin.userInfo().isEmpty() &&
           !origin.hasQuery() && !origin.hasFragment() &&
           (origin.scheme() == "https" ||
            (origin.scheme() == "http" &&
             (origin.host() == "127.0.0.1" || origin.host() == "localhost")));
}
} // namespace
ControlV2Client::ControlV2Client(QUrl origin, QObject* parent)
    : QObject(parent), origin_(std::move(origin)), credentials_(storageNamespace(origin_)) {
    const auto installation = credentials_.read("installation-id", &storageReadError_);
    if (!storageReadError_.isEmpty())
        return;
    const auto session = credentials_.read("user-session", &storageReadError_);
    if (!storageReadError_.isEmpty())
        return;
    const auto pins = credentials_.read("host-pins", &storageReadError_);
    if (!storageReadError_.isEmpty())
        return;
    QJsonParseError parse;
    const auto sessionDocument = QJsonDocument::fromJson(session, &parse);
    if (!session.isEmpty() &&
        (parse.error != QJsonParseError::NoError || !sessionDocument.isObject())) {
        storageReadError_ =
            "The stored remote session is invalid; existing credentials were preserved.";
        return;
    }
    const auto pinsDocument = QJsonDocument::fromJson(pins, &parse);
    if (!pins.isEmpty() && (parse.error != QJsonParseError::NoError || !pinsDocument.isObject())) {
        storageReadError_ = "The stored host pins are invalid; existing trust was preserved.";
        return;
    }
    installationId_ = QString::fromUtf8(installation);
    credential_ = sessionDocument.object();
    deviceId_ = credential_.value("deviceId").toString();
    keyVersion_ = credential_.value("deviceKeyVersion").toInt(1);
    hostPinsStored_ = !pins.isEmpty();
    hostPins_ = pinsDocument.object();
}
std::optional<QStringList> ControlV2Client::entitlements() const {
    const QJsonValue value = credential_.value("entitlements");
    if (!value.isArray())
        return std::nullopt;
    QStringList names;
    for (const QJsonValue& name : value.toArray())
        if (name.isString())
            names.append(name.toString());
    return names;
}
bool ControlV2Client::storeHostPins(const QJsonObject& pins, QString* error) {
    if (!storageReadError_.isEmpty()) {
        if (error)
            *error = storageReadError_;
        return false;
    }
    if (!credentials_.write("host-pins", QJsonDocument(pins).toJson(QJsonDocument::Compact), error))
        return false;
    hostPins_ = pins;
    hostPinsStored_ = true;
    // A pin change invalidates every host key verified against the previous set.
    signerVersions_.clear();
    return true;
}
int ControlV2Client::pinnedVersion(const QString& machineId) const {
    // Pins are "machine/version" -> fingerprint; the machine id itself may contain '/'.
    int newest = 0;
    for (auto it = hostPins_.constBegin(); it != hostPins_.constEnd(); ++it) {
        const qsizetype slash = it.key().lastIndexOf(QLatin1Char('/'));
        if (slash < 0 || it.key().left(slash) != machineId)
            continue;
        bool ok = false;
        const int version = it.key().mid(slash + 1).toInt(&ok);
        if (ok && version > newest)
            newest = version;
    }
    return newest;
}
QString ControlV2Client::pinnedFingerprint(const QString& machineId) const {
    const int version = pinnedVersion(machineId);
    return version > 0
               ? hostPins_.value(QStringLiteral("%1/%2").arg(machineId).arg(version)).toString()
               : QString{};
}
QJsonObject ControlV2Client::identity(QString* error) {
    if (!storageReadError_.isEmpty()) {
        if (error)
            *error = storageReadError_;
        return {};
    }
    if (installationId_.isEmpty()) {
        installationId_ = "desktop_" + QUuid::createUuid().toString(QUuid::Id128);
        if (!credentials_.write("installation-id", installationId_.toUtf8(), error)) {
            installationId_.clear();
            return {};
        }
    }
    const auto keys = crypto_.publicKeys(error);
    return keys.isEmpty() ? QJsonObject{}
                          : QJsonObject{{"installationId", installationId_}, {"keys", keys}};
}
void ControlV2Client::request(const QByteArray& method, const QString& path, const QJsonValue& body,
                              const QString& bearer, Reply done) {
    if (!allowedOrigin(origin_)) {
        done(0, {}, "Control origin must be HTTPS or loopback HTTP.");
        return;
    }
    const auto epoch = epoch_;
    QNetworkRequest request(daemon::controlEndpoint(origin_, path));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(requestTimeoutMilliseconds_);
    request.setRawHeader("Accept", "application/json");
    request.setRawHeader("Content-Type", "application/json");
    request.setRawHeader("X-KetPlus-Control-Version", "2");
    // ADR 0141: both names until the relay reads the new one.
    request.setRawHeader("X-FaifoCode-Control-Version", "2");
    if (!bearer.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + bearer.toUtf8());
    const auto encoded = body.isObject()
                             ? QJsonDocument(body.toObject()).toJson(QJsonDocument::Compact)
                             : QByteArray{};
    auto* reply = transport_->sendCustomRequest(request, method, encoded);
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > 1024 * 1024)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, epoch, answers = transportAnswers_, resets = transportResets_,
             done = std::move(done)] {
                const auto status =
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                const auto bytes = reply->isOpen() ? reply->read(1024 * 1024 + 1) : QByteArray{};
                QJsonParseError parse;
                const auto json = QJsonDocument::fromJson(bytes, &parse);
                const QJsonValue body =
                    json.isObject() ? QJsonValue(json.object()) : QJsonValue(json.array());
                QString failure;
                if (epoch != epoch_)
                    failure = "Account changed while the request was pending.";
                else if (bytes.size() > 1024 * 1024 || parse.error != QJsonParseError::NoError)
                    failure = "Invalid or oversized Control response.";
                else if (status == 0 ||
                         (reply->error() > QNetworkReply::NoError && reply->error() < 100))
                    failure = "Control transport failed.";
                const auto error = reply->error();
                reply->deleteLater();
                if (status != 0) {
                    ++transportAnswers_;
                } else if (error == QNetworkReply::TimeoutError && answers == transportAnswers_ &&
                           resets == transportResets_) {
                    // A connection whose TLS handshake never ends (the Mac changed network after
                    // sending its hello) holds Qt's slot for the relay: every later request queued
                    // behind it and timed out, and none opened a new connection. Nothing answered
                    // since this request was sent, so the pool is dropped and the next request
                    // connects afresh; requests still in flight end as failed transport, with their
                    // callbacks.
                    ++transportResets_;
                    transport_->clearConnectionCache();
                }
                done(status, failure.isEmpty() ? body : QJsonValue{}, failure);
            });
}
void ControlV2Client::authorized(const QByteArray& method, const QString& path,
                                 const QJsonValue& body, Callback done, const bool resend) {
    const auto epoch = epoch_;
    accessToken([this, epoch, method, path, body, resend,
                 done = std::move(done)](const QString& token, const QString& error) {
        if (epoch != epoch_ || !error.isEmpty()) {
            done({}, error.isEmpty() ? "Account changed." : error);
            return;
        }
        request(method, path, body, token,
                [this, method, path, body, token, resend, done = std::move(done)](
                    int status, const QJsonValue& value, const QString& error) {
                    if (!error.isEmpty() || (status >= 200 && status < 300)) {
                        done(value, error);
                        return;
                    }
                    // A coded answer is the relay's verdict. Without a code, a server error, a
                    // timeout or a rate limit is the link (kept and retried); anything else refuses
                    // this request.
                    const auto code = value.toObject().value("code").toString();
                    const bool temporary = status >= 500 || status == 408 || status == 429;
                    if (resend && code == QLatin1String("invalid_access") &&
                        (refreshing_ || token != credential_.value("accessToken").toString())) {
                        // The session was rotated while this request was in flight.
                        authorized(method, path, body, done, false);
                        return;
                    }
                    if (relayAccessRefused(code))
                        entitlementRefused(token);
                    done(value, !code.isEmpty() ? code
                                : temporary     ? QStringLiteral("Control transport failed.")
                                                : QStringLiteral("Control refused the request."));
                });
    });
}
void ControlV2Client::listSessions(Callback done) {
    authorized("GET", "/v2/mobile/sessions", {}, std::move(done));
}
void ControlV2Client::listMachines(Callback done) {
    authorized("GET", "/v2/machines", {}, std::move(done));
}
void ControlV2Client::listWorktrees(Callback done) {
    authorized("GET", "/v2/mobile/worktrees", {}, std::move(done));
}
} // namespace faifocode::remote
