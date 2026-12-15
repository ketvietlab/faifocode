#pragma once
// Options of `faifoctl probe`. The endpoint is always an argument: the tool has no built-in
// address, and the real relay's address never belongs in this public repository.
#include <QString>
#include <QStringList>
#include <QUrl>

namespace faifocode::probe {

enum class Mode { Http, WebSocket };

struct Options {
    Mode mode = Mode::Http;
    QUrl url;
    // Http: request paths, taken in turn, one request per tick. WebSocket: the first one is
    // the socket's path.
    QStringList paths;
    // Time between the starts of two measurements. The command line refuses less than a second
    // (kMinIntervalMs); a test of the runner may use a shorter one.
    int intervalMs = 1000;
    // Stop after this many measurements, or after this long. At least one is set.
    int count = 0;
    qint64 durationMs = 0;
    // Deadline of one measurement.
    int timeoutMs = 10000;
    bool reuse = false;
    bool http2 = false;
    // Accept any certificate: only for a loopback test server with a self-signed certificate.
    bool insecure = false;
    // WebSocket: hold the connection without pinging and record only its drops.
    bool idle = false;
    QString label;
    QString outputPath;
    QString tokenFile;
    QString tokenEnv;
    // The WebSocket access token, read from tokenFile or the environment and never logged.
    QByteArray token;
};

constexpr int kMinIntervalMs = 1000;
constexpr int kDefaultTimeoutMs = 10000;
inline const char* kDefaultTokenEnv = "FAIFOCODE_PROBE_TOKEN";

struct ParseResult {
    bool ok = false;
    // --help was given; text holds the usage and is not an error.
    bool help = false;
    Options options;
    // Usage text on help, otherwise the reason the arguments were refused.
    QString text;
};

// `arguments` are the words after `probe`: the mode (http | ws) and its options.
ParseResult parseOptions(const QStringList& arguments);

// Reads the WebSocket token from the file or the environment variable into options.token.
// False, with `reason` (never the token), when there is none.
bool loadToken(Options& options, QString& reason);

// The path to request: the path of the URL, if any, followed by `path`.
QString requestPath(const Options& options, const QString& path);

} // namespace faifocode::probe
