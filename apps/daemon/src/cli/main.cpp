#include "DaemonClient.h"
#include "PairingTerminalQr.h"
#include "ProbeCommand.h"
#include "SessionCatalogReader.h"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QTemporaryFile>
#include <QTextStream>
#include <QTimer>
#include <functional>

namespace {

// What `tools install` agrees to (docs/decisions/2026-12-25-agent-tool-downloads.md).
void printToolConsent(const QJsonObject& status, const QString& agent) {
    for (const auto& value : status.value("tools").toArray()) {
        const QJsonObject tool = value.toObject();
        if (tool.value("agent").toString() != agent || !tool.value("enabled").toBool())
            continue;
        QTextStream(stderr)
            << "Downloading " << agent << ' ' << tool.value("listed_version").toString() << " from "
            << tool.value("vendor").toString() << " (" << tool.value("host").toString() << ", "
            << QLocale::c().formattedDataSize(tool.value("total_bytes").toInteger()) << ").\n"
            << "Terms of use: " << tool.value("terms_url").toString() << '\n'
            << "From now on, when a new FaifoCode version changes the tested version, this "
               "machine downloads it without asking again.\n";
    }
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("faifoctl");
    // `faifoctl probe` measures a relay endpoint given on its command line; it never talks to
    // the daemon, so it takes the arguments before the daemon options below.
    if (argc > 1 && QByteArrayView(argv[1]) == "probe")
        return faifocode::probe::runProbeCommand(app, app.arguments().mid(2));
    QCommandLineParser parser;
    parser.setApplicationDescription("Manage a running FaifoEngine without a Desktop UI.");
    parser.addHelpOption();
    parser.addOptions(
        {{"socket", "Local socket path.", "path"},
         {"token-file", "Owner-only local token file.", "path"},
         {"timeout", "Deadline in seconds.", "seconds", "30"},
         {"previous", "Remove only the previous version (tools remove)."},
         {"qr", "Display an iPhone pairing QR in the terminal (pairing create only)."},
         {"runner", "Runner to pair this desktop with (runner pair create).", "id"}});
    parser.addPositionalArgument(
        "command",
        "status | login | logout | doctor | workspace | pairing | device | runner | sessions | "
        "daemon | tools | call | probe (see `faifoctl probe --help`)");
    parser.addPositionalArgument("arguments",
                                 "workspace add/list/remove; pairing create [--qr]; "
                                 "pairing status/revoke TICKET; "
                                 "pairing approve TICKET CLAIM_DIGEST; "
                                 "device revoke; runner pair create|status|approve|reject, "
                                 "runner list|disable|enable|remove|unpair; "
                                 "daemon start; tools status, tools install|rollback|remove AGENT "
                                 "[--previous]; call OPERATION [JSON|-]",
                                 "[arguments...]");
    parser.process(app);
    auto args = parser.positionalArguments();
    if (args.isEmpty())
        parser.showHelp(2);
    if (parser.isSet("socket"))
        qputenv("FAIFOCODE_DAEMON_SOCKET", parser.value("socket").toUtf8());
    if (parser.isSet("token-file"))
        qputenv("FAIFOCODE_DAEMON_TOKEN_FILE", parser.value("token-file").toUtf8());
    const QString command = args.takeFirst();
    // `daemon start` is the one command that starts FaifoEngine; after a Store update the helper
    // that reopens FaifoCode runs it (ADR 2026-12-08).
    const bool startEngine = command == "daemon" && args == QStringList{"start"};
    if (!startEngine)
        qputenv("FAIFOCODE_DISABLE_DAEMON_AUTOSTART", "1");
    const bool showQr = parser.isSet("qr");
    if (showQr && (command != "pairing" || args != QStringList{"create"})) {
        QTextStream(stderr) << "--qr is only valid with pairing create.\n";
        return 2;
    }
    QString operation;
    QJsonObject payload;
    if (startEngine) {
        args.clear();
        operation = "remote.status";
    } else if (command == "status")
        operation = "remote.status";
    else if (command == "login")
        operation = "remote.sign_in.device";
    else if (command == "logout")
        operation = "remote.sign_out";
    else if (command == "doctor")
        operation = "provider.runtime_status";
    else if (command == "sessions")
        operation = "session.list";
    else if (command == "workspace" && !args.isEmpty()) {
        const auto action = args.takeFirst();
        if (action == "list")
            operation = "workspace.list";
        else if ((action == "add" || action == "remove") && args.size() == 1) {
            operation = action == "add" ? "workspace.register" : "workspace.unregister";
            payload.insert("path", args.takeFirst());
        }
    } else if ((command == "pairing" || command == "device") && !args.isEmpty()) {
        const auto action = args.takeFirst();
        if (command == "pairing" && action == "create")
            operation = "remote.pairing.create";
        else if (command == "pairing" && action == "approve" && args.size() == 2) {
            // Approval names the claim digest `pairing status` showed (ADR 0034).
            operation = "remote.pairing.approve";
            payload.insert("ticket_id", args.takeFirst());
            payload.insert("claim_digest", args.takeFirst());
        } else if ((action == "status" || action == "revoke") && args.size() == 1) {
            operation = "remote." + command + "." + action;
            payload.insert(command == "pairing" ? "ticket_id" : "device_id", args.takeFirst());
        }
    } else if (command == "runner" && !args.isEmpty()) {
        // Approval names the code `runner pair status` showed; nothing approves on its own.
        const auto action = args.takeFirst();
        if (action == "pair" && !args.isEmpty()) {
            const auto step = args.takeFirst();
            if (step == "create" && args.isEmpty()) {
                operation = "runner.pairing.create";
                if (parser.isSet("runner"))
                    payload.insert("runner_id", parser.value("runner"));
            } else if ((step == "status" || step == "reject") && args.size() == 1) {
                operation = "runner.pairing." + step;
                payload.insert("ticket_id", args.takeFirst());
            } else if (step == "approve" && args.size() == 2) {
                operation = "runner.pairing.approve";
                payload.insert("ticket_id", args.takeFirst());
                payload.insert("code", args.takeFirst());
            }
        } else if (action == "list" && args.isEmpty()) {
            operation = "runner.list";
        } else if ((action == "disable" || action == "enable" || action == "remove" ||
                    action == "unpair") &&
                   args.size() == 1) {
            operation = "runner." + action;
            payload.insert("runner_id", args.takeFirst());
        }
    } else if (command == "tools" && !args.isEmpty()) {
        const auto action = args.takeFirst();
        if (action == "status" && args.isEmpty()) {
            operation = "tools.status";
        } else if ((action == "install" || action == "rollback" || action == "remove") &&
                   args.size() == 1) {
            operation = "tools." + action;
            payload.insert("agent", args.takeFirst());
            if (action == "remove" && parser.isSet("previous"))
                payload.insert("previous_only", true);
        }
    } else if (command == "call" && !args.isEmpty()) {
        operation = args.takeFirst();
        if (args.size() == 1) {
            QByteArray bytes;
            if (args.first() == "-") {
                QFile input;
                if (!input.open(stdin, QIODevice::ReadOnly))
                    return 2;
                bytes = input.read(1024 * 1024 + 1);
            } else
                bytes = args.first().toUtf8();
            args.clear();
            const auto document = QJsonDocument::fromJson(bytes);
            if (bytes.size() > 1024 * 1024 || !document.isObject()) {
                QTextStream(stderr) << "Payload must be a JSON object below 1 MiB.\n";
                return 2;
            }
            payload = document.object();
        }
    }
    bool validTimeout = false;
    const int seconds = parser.value("timeout").toInt(&validTimeout);
    if (operation.isEmpty() || !args.isEmpty() || !validTimeout || seconds < 1 || seconds > 3600 ||
        (parser.isSet("runner") && operation != "runner.pairing.create") ||
        (parser.isSet("previous") && operation != "tools.remove")) {
        QTextStream(stderr) << "Invalid command or deadline. Use --help.\n";
        return 2;
    }
    if (showQr && faifocode::cli::pairingTerminalColumns() <= 0) {
        QTextStream(stderr) << "--qr requires an interactive terminal with a known width. "
                               "Allocate a TTY with ssh -t and run the command directly.\n";
        return 2;
    }
    int result = 1;
    faifocode::remote::DaemonClient client;
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, &app, [&] {
        QTextStream(stderr)
            << "FaifoEngine operation timed out. Check the service and socket paths.\n";
        app.quit();
    });
    deadline.start(seconds * 1000);
    QTimer poll;
    poll.setInterval(1000);
    bool statusInFlight = false;
    const auto finish = [&](const QJsonObject& value, const QString& error) {
        if (!error.isEmpty() && value.contains("error_code") && command == "runner")
            QTextStream(stderr) << value.value("error_code").toString() << ": " << error << '\n';
        else if (!error.isEmpty())
            QTextStream(stderr) << error << '\n';
        else if (showQr) {
            const QString qrError = faifocode::cli::printPairingTerminalQr(value);
            if (qrError.isEmpty())
                result = 0;
            else
                QTextStream(stderr) << qrError << '\n';
        } else {
            QTextStream(stdout) << QJsonDocument(value).toJson(QJsonDocument::Indented);
            result = 0;
        }
        app.quit();
    };
    QObject::connect(&poll, &QTimer::timeout, &app, [&] {
        if (statusInFlight)
            return;
        statusInFlight = true;
        client.call(
            "remote.status", {}, {}, 0, [&](const QJsonObject& value, const QString& error) {
                statusInFlight = false;
                if (!error.isEmpty()) {
                    finish(value, error);
                    return;
                }
                if (!value.value("sign_in_pending").toBool()) {
                    const auto failure = value.value("sign_in_error").toString();
                    finish(value,
                           failure.isEmpty() && value.value("machine_id").toString().isEmpty()
                               ? QStringLiteral("Sign-in did not enroll this machine.")
                               : failure);
                }
            });
    });
    QTemporaryFile tombstones;
    bool spoolOk = true;
    bool firstTombstone = true;
    if (command == "sessions") {
        if (!tombstones.open()) {
            QTextStream(stderr) << "Cannot create the private catalog spool.\n";
            return 1;
        }
        faifocode::remote::readSessionCatalog(
            &client, &app, [] { return true; },
            [&](const QJsonArray& rows, bool reset) {
                if (reset) {
                    spoolOk = tombstones.resize(0) && tombstones.seek(0);
                    firstTombstone = true;
                }
                for (const auto& row : rows) {
                    const auto bytes = (firstTombstone ? QByteArray{} : QByteArray(",")) +
                                       QJsonDocument(row.toObject()).toJson(QJsonDocument::Compact);
                    spoolOk = spoolOk && tombstones.write(bytes) == bytes.size();
                    firstTombstone = false;
                }
            },
            [&](const QJsonObject& value, const QString& error) {
                if (!error.isEmpty() || !value.contains("deleted_sessions_page_version")) {
                    finish(value, error);
                    return;
                }
                if (!spoolOk || !tombstones.flush() || !tombstones.seek(0)) {
                    finish({}, "Cannot spool the deletion catalog.");
                    return;
                }
                // Keep the existing one-object JSON output without holding its history in RAM.
                QFile output;
                if (!output.open(stdout, QIODevice::WriteOnly)) {
                    finish({}, "Cannot write the session catalog.");
                    return;
                }
                auto tail = value;
                tail.remove("deleted_sessions");
                tail.remove("deleted_sessions_next");
                tail.remove("deleted_sessions_page_version");
                tail.remove("deleted_sessions_snapshot");
                const auto write = [&](const QByteArray& bytes) {
                    return output.write(bytes) == bytes.size();
                };
                bool ok = write("{\"deleted_sessions\":[");
                while (ok && !tombstones.atEnd()) {
                    const auto bytes = tombstones.read(64 * 1024);
                    ok = !bytes.isEmpty() && write(bytes);
                }
                ok = ok && write("],") &&
                     write(QJsonDocument(tail).toJson(QJsonDocument::Compact).mid(1)) &&
                     write("\n") && output.flush();
                if (!ok)
                    QTextStream(stderr) << "Cannot write the session catalog.\n";
                result = ok ? 0 : 1;
                app.quit();
            });
    } else if (command == "tools" && operation == "tools.install") {
        // The first install is the consent for this machine: say what is agreed to before it.
        client.call("tools.status", {}, {}, 0, [&](const QJsonObject& value, const QString& error) {
            if (!error.isEmpty()) {
                finish(value, error);
                return;
            }
            printToolConsent(value, payload.value("agent").toString());
            client.call(operation, payload, {}, 0, finish);
        });
    } else
        client.call(operation, payload, {}, 0, [&](const QJsonObject& value, const QString& error) {
            if (command != "login" || !error.isEmpty()) {
                finish(value, error);
                return;
            }
            QTextStream(stdout) << QJsonDocument(value).toJson(QJsonDocument::Indented);
            deadline.start(qMin(3600, qMax(seconds, 610)) * 1000);
            poll.start();
        });
    app.exec();
    return result;
}
