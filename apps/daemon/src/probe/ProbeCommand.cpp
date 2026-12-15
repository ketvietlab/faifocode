#include "ProbeCommand.h"
#include "ProbeOptions.h"
#include "ProbeRunner.h"
#include "ProbeSummary.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QTextStream>

namespace faifocode::probe {

int runProbeCommand(QCoreApplication& app, const QStringList& arguments) {
    QTextStream out(stdout);
    QTextStream err(stderr);
    auto parsed = parseOptions(arguments);
    if (parsed.help) {
        out << parsed.text;
        return kExitOk;
    }
    if (!parsed.ok) {
        err << parsed.text << '\n';
        return kExitUsage;
    }
    Options& options = parsed.options;
    if (options.mode == Mode::WebSocket) {
        QString reason;
        if (!loadToken(options, reason)) {
            // Nothing is measured; say so in the file too, so a merged report shows the gap.
            err << "probe ws skipped: " << reason << ".\n";
            if (!options.outputPath.isEmpty()) {
                QFile file(options.outputPath);
                if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
                    file.write(QJsonDocument(QJsonObject{{"v", 1},
                                                         {"kind", "skipped"},
                                                         {"label", options.label},
                                                         {"mode", "ws"},
                                                         {"reason", "no_token"}})
                                   .toJson(QJsonDocument::Compact) +
                               '\n');
            }
            return kExitSkipped;
        }
    }
    ProbeRunner runner(options);
    QString error;
    int result = kExitOk;
    QObject::connect(&runner, &ProbeRunner::finished, &app, [&] {
        out << formatSummary(runner.summary());
        out.flush();
        app.quit();
    });
    if (!runner.start(error)) {
        err << error << '\n';
        return kExitFailed;
    }
    app.exec();
    return result;
}

} // namespace faifocode::probe
