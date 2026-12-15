#include "ProbeOptions.h"
#include <QCommandLineParser>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QtGlobal>

namespace faifocode::probe {
namespace {

bool validPath(const QString& path) {
    static const QRegularExpression pattern("^/[!-~]*$");
    return pattern.match(path).hasMatch();
}

// A positive number of seconds as milliseconds; false for text, zero or a negative value.
bool seconds(const QString& text, double maximum, qint64& milliseconds) {
    bool ok = false;
    const double value = text.toDouble(&ok);
    if (!ok || !(value > 0) || value > maximum)
        return false;
    milliseconds = qint64(value * 1000.0 + 0.5);
    return true;
}

} // namespace

QString requestPath(const Options& options, const QString& path) {
    QString base = options.url.path();
    while (base.endsWith('/'))
        base.chop(1);
    return (base + path).isEmpty() ? QStringLiteral("/") : base + path;
}

ParseResult parseOptions(const QStringList& arguments) {
    ParseResult result;
    const auto refuse = [&](const QString& reason) {
        result.text = reason;
        return result;
    };
    QCommandLineParser parser;
    parser.setApplicationDescription(
        "Measure the connection to a relay: DNS, TCP, TLS, first byte and total time of HTTP "
        "requests (probe http), or the WebSocket upgrade, ping round trips and drops (probe ws).");
    parser.addHelpOption();
    parser.addPositionalArgument("mode", "http | ws");
    parser.addOptions({
        {"url", "Endpoint, https://HOST[:PORT] or http://HOST[:PORT] (required).", "url"},
        {"path",
         "Request path; repeat for several, taken in turn (http, default /). ws: the "
         "socket path (required).",
         "path"},
        {"interval", "Seconds between two measurements, at least 1 (default 1).", "seconds", "1"},
        {"count", "Stop after this many measurements.", "n"},
        {"duration", "Stop after this many seconds.", "seconds"},
        {"timeout", "Deadline of one measurement in seconds (default 10).", "seconds", "10"},
        {"reuse", "http: keep one connection and measure the request only."},
        {"http2", "http: offer h2 in ALPN (https only)."},
        {"idle", "ws: hold the connection without pings and record its drops."},
        {"token-file", "ws: file with the access token (first line).", "path"},
        {"token-env",
         "ws: environment variable with the access token (default "
         "FAIFOCODE_PROBE_TOKEN).",
         "name"},
        {"label", "Free text copied to every line, for example the measuring site.", "text"},
        {"output", "File for the JSON lines and the summary.", "path"},
        {"insecure", "Accept any certificate; for a loopback test server only."},
    });
    if (arguments.isEmpty())
        return refuse("Missing mode: http or ws. Use probe --help.");
    QStringList argv{"probe"};
    argv += arguments;
    if (!parser.parse(argv))
        return refuse(parser.errorText());
    if (parser.isSet("help")) {
        result.help = true;
        result.text = parser.helpText();
        return result;
    }
    const auto positional = parser.positionalArguments();
    if (positional.size() != 1 || (positional[0] != "http" && positional[0] != "ws"))
        return refuse("Expected exactly one mode: http or ws.");
    Options& options = result.options;
    options.mode = positional[0] == "ws" ? Mode::WebSocket : Mode::Http;

    options.url = QUrl(parser.value("url"), QUrl::StrictMode);
    const QString scheme = options.url.scheme();
    if (!parser.isSet("url") || !options.url.isValid() || options.url.host().isEmpty() ||
        (scheme != "https" && scheme != "http") || !options.url.userInfo().isEmpty() ||
        options.url.hasQuery() || options.url.hasFragment())
        return refuse("--url is required: https://HOST[:PORT] or http://HOST[:PORT].");

    qint64 value = 0;
    if (!seconds(parser.value("interval"), 3600, value))
        return refuse("--interval must be a number of seconds.");
    if (value < kMinIntervalMs)
        return refuse("--interval below 1 second is refused: a measuring site sends at most one "
                      "request per second.");
    options.intervalMs = int(value);
    if (!seconds(parser.value("timeout"), 600, value))
        return refuse("--timeout must be a number of seconds.");
    options.timeoutMs = int(value);
    if (parser.isSet("count")) {
        bool ok = false;
        options.count = parser.value("count").toInt(&ok);
        if (!ok || options.count < 1 || options.count > 1000000)
            return refuse("--count must be a positive number.");
    }
    if (parser.isSet("duration")) {
        if (!seconds(parser.value("duration"), 7 * 24 * 3600, value))
            return refuse("--duration must be a number of seconds.");
        options.durationMs = value;
    }
    options.idle = parser.isSet("idle");
    if (options.count == 0 && options.durationMs == 0)
        return refuse("Give --count or --duration: a probe never runs without an end.");
    if (options.idle && options.durationMs == 0)
        return refuse("--idle needs --duration.");
    if (options.idle && options.count > 0)
        return refuse("--idle is timed by --duration, not --count.");

    options.paths = parser.values("path");
    for (const auto& path : std::as_const(options.paths))
        if (!validPath(path))
            return refuse("--path must start with / and have no spaces or control characters.");
    options.reuse = parser.isSet("reuse");
    options.http2 = parser.isSet("http2");
    options.insecure = parser.isSet("insecure");
    options.label = parser.value("label");
    options.outputPath = parser.value("output");
    options.tokenFile = parser.value("token-file");
    options.tokenEnv = parser.isSet("token-env") ? parser.value("token-env")
                                                 : QString::fromLatin1(kDefaultTokenEnv);
    if (options.mode == Mode::Http) {
        if (options.idle || !options.tokenFile.isEmpty() || parser.isSet("token-env"))
            return refuse("--idle, --token-file and --token-env belong to probe ws.");
        if (options.http2 && scheme != "https")
            return refuse("--http2 needs an https URL.");
        if (options.paths.isEmpty())
            options.paths << "/";
    } else {
        if (options.paths.size() != 1)
            return refuse("probe ws needs exactly one --path: the socket path.");
        if (options.reuse || options.http2)
            return refuse("--reuse and --http2 belong to probe http.");
    }
    result.ok = true;
    return result;
}

bool loadToken(Options& options, QString& reason) {
    QByteArray token;
    if (!options.tokenFile.isEmpty()) {
        QFile file(options.tokenFile);
        if (!file.open(QIODevice::ReadOnly)) {
            reason = "the token file cannot be read";
            return false;
        }
        token = file.readLine(4096).trimmed();
    } else
        token = qgetenv(options.tokenEnv.toUtf8().constData()).trimmed();
    if (token.isEmpty()) {
        reason =
            options.tokenFile.isEmpty()
                ? QStringLiteral("no token in the environment variable %1").arg(options.tokenEnv)
                : QStringLiteral("the token file is empty");
        return false;
    }
    if (token.contains('\r') || token.contains('\n') || token.contains('\0')) {
        reason = "the token has control characters";
        return false;
    }
    options.token = token;
    return true;
}

} // namespace faifocode::probe
