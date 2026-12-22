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
    if (current.value("asks").toBool())
        return tr("Waiting for your answer in its conversation");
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
    const auto reason = current.value("reason").toString();
    if (reason == u"approval_withdrawn")
        return tr("Its approval was withdrawn while it waited, so nothing ran.");
    if (reason == u"worktree_replaced")
        return tr("The worktree was removed and made again while it waited, so nothing ran.");
    if (reason == u"permission_denied")
        return tr("The worktree changed while it waited and the conversation’s permission did not "
                  "let it start, so nothing ran.");
    if (reason == u"daemon_restart_before_launch")
        return tr("FaifoCode restarted while it waited, so nothing ran.");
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
    return reason.isEmpty() ? tr("It ended before it finished.")
                            : tr("It ended before it finished (%1).").arg(reason);
}

} // namespace faifocode
