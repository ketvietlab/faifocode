#pragma once
// One measurement of the relay probe: a request to an HTTP(S) endpoint or an event of a
// WebSocket connection. Samples are written as JSON lines (docs/relay-probe.md).
#include <QAbstractSocket>
#include <QDateTime>
#include <QJsonObject>
#include <QMap>
#include <QString>

namespace faifocode::probe {

struct Sample {
    // "http", "ws_open", "ws_ping" or "ws_drop".
    QString kind;
    int seq = 0;
    // Start of the measurement, UTC.
    QDateTime at;
    QString path;
    // Phase name (dns, tcp, tls, ttfb, total, upgrade, rtt) to milliseconds. A phase that did
    // not happen, such as the handshake of a reused connection, has no entry.
    QMap<QString, double> phases;
    // HTTP status; 0 when none arrived or the h2 status could not be decoded.
    int status = 0;
    QString httpVersion;
    bool reused = false;
    // timeout, reset, refused, dns, tls, network, protocol, token or other; empty on success.
    QString error;
    // Phase that was running when the error happened: dns, tcp, tls, request or response.
    QString errorPhase;
    QString detail;
    // ws_drop only: close code (1006 without a close frame), reason, lifetime in milliseconds.
    int closeCode = -1;
    QString closeReason;
    double heldMs = -1;
    // ws_open only: number of connection attempts after the first one.
    int reconnects = 0;
};

// The error name of a socket error: dns, refused, reset, timeout, tls, network or other.
QString errorKindOf(QAbstractSocket::SocketError error);
// The phases a kind reports; a missing one is written as null so every line has one shape.
QStringList phasesOf(const QString& kind);
// A phase value for the file: three decimals.
double roundMs(double value);
QJsonObject toJson(const Sample& sample, const QString& label);

} // namespace faifocode::probe
