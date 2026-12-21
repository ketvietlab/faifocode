#include "app/WorktreeSetupText.h"

#include <QCoreApplication>
#include <QJsonArray>

namespace faifocode {
namespace {
QString tr(const char* source) {
    return QCoreApplication::translate("WorktreeSetupDialog", source);
}
} // namespace

QString setupLiveTitle(const QJsonObject& current) {
    const auto progress = current.value("progress").toObject();
    const auto state = current.value("state").toString();
    const auto runner = current.value("runner").toObject().value("name").toString();
    const bool remote = current.value("runs_on").isArray();
    if (state == u"stopping")
        return tr("Stopping the setup…");
    if (state == u"queued" || (remote && runner.isEmpty()))
        return remote ? tr("Waiting for a Runner with %1")
                            .arg(current.value("runs_on").toArray().first().toString())
                      : tr("Waiting for another setup on this machine");
    const auto name = progress.value("name").toString();
    const auto where = runner.isEmpty() ? QString() : tr(" on %1").arg(runner);
    if (name.isEmpty())
        return tr("Starting the setup%1…").arg(where);
    return tr("Step %1 of %2%3: %4")
        .arg(progress.value("step").toInt())
        .arg(progress.value("total").toInt())
        .arg(where, name);
}

QString setupFailure(const QJsonObject& current) {
    const auto progress = current.value("progress").toObject();
    const auto outcome = progress.value("outcome").toString();
    const auto detail = progress.value("detail").toString();
    if (current.value("reason") == "setup_changed")
        return tr("The commands or the files they use changed while it waited. Read them and "
                  "approve them again.");
    if (outcome == u"changed")
        return tr("%1 changed after you approved it, so nothing after it ran.").arg(detail);
    if (outcome == u"directory")
        return tr("The folder %1 was not there.").arg(detail);
    if (outcome == u"output")
        return tr("Setup ended without making %1.").arg(detail);
    if (current.value("state") == "timed_out")
        return tr("It took longer than its time limit. Later steps did not run.");
    if (outcome == u"failed")
        return tr("“%1” ended with code %2. Later steps did not run; trying again starts at "
                  "this step.")
            .arg(progress.value("name").toString())
            .arg(progress.value("exit_code").toInt());
    const auto reason = current.value("reason").toString();
    return reason.isEmpty() ? tr("It ended before it finished.")
                            : tr("It ended before it finished (%1).").arg(reason);
}

} // namespace faifocode
