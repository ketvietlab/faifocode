#include "ProbeSample.h"
#include <QAbstractSocket>
#include <QJsonValue>
#include <cmath>

namespace faifocode::probe {

QString errorKindOf(QAbstractSocket::SocketError error) {
    switch (error) {
    case QAbstractSocket::HostNotFoundError:
        return "dns";
    case QAbstractSocket::ConnectionRefusedError:
        return "refused";
    case QAbstractSocket::RemoteHostClosedError:
        return "reset";
    case QAbstractSocket::SocketTimeoutError:
        return "timeout";
    case QAbstractSocket::SslHandshakeFailedError:
    case QAbstractSocket::SslInternalError:
    case QAbstractSocket::SslInvalidUserDataError:
        return "tls";
    case QAbstractSocket::NetworkError:
    case QAbstractSocket::SocketAccessError:
        return "network";
    default:
        return "other";
    }
}

QStringList phasesOf(const QString& kind) {
    if (kind == "http")
        return {"dns", "tcp", "tls", "ttfb", "total"};
    if (kind == "ws_open")
        return {"upgrade"};
    if (kind == "ws_ping")
        return {"rtt"};
    return {};
}

double roundMs(double value) { return std::round(value * 1000.0) / 1000.0; }

QJsonObject toJson(const Sample& sample, const QString& label) {
    QJsonObject json{{"v", 1},
                     {"label", label},
                     {"kind", sample.kind},
                     {"seq", sample.seq},
                     {"at", sample.at.toUTC().toString(Qt::ISODateWithMs)}};
    if (!sample.path.isEmpty())
        json.insert("path", sample.path);
    for (const auto& phase : phasesOf(sample.kind))
        json.insert(phase + "_ms", sample.phases.contains(phase)
                                       ? QJsonValue(roundMs(sample.phases.value(phase)))
                                       : QJsonValue(QJsonValue::Null));
    if (sample.kind == "http") {
        json.insert("status", sample.status);
        json.insert("http_version", sample.httpVersion);
        json.insert("reused", sample.reused);
    }
    if (sample.kind == "ws_open")
        json.insert("reconnects", sample.reconnects);
    if (sample.kind == "ws_drop") {
        json.insert("close_code", sample.closeCode);
        json.insert("close_reason", sample.closeReason);
        json.insert("held_ms", roundMs(sample.heldMs));
    }
    json.insert("error",
                sample.error.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(sample.error));
    if (!sample.error.isEmpty()) {
        json.insert("error_phase", sample.errorPhase);
        json.insert("detail", sample.detail);
    }
    return json;
}

} // namespace faifocode::probe
