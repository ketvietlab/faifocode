#include "setup/SetupPlan.h"

#include <QJsonArray>

namespace faifocode::daemon::setup {

QJsonObject planJson(const SetupPlan& plan) {
    const auto baseJson = [](const BaseRef& base) {
        return QJsonObject{{QStringLiteral("ref"), base.ref},
                           {QStringLiteral("label"), base.label},
                           {QStringLiteral("reason"), base.reason},
                           {QStringLiteral("commit"), base.commit}};
    };
    QJsonObject config{{QStringLiteral("path"), QString::fromLatin1(configPath)}};
    config.insert(QStringLiteral("state"), plan.configState == ConfigFile::State::Found &&
                                                   plan.errorCode != u"config_invalid"
                                               ? QStringLiteral("ready")
                                           : plan.configState == ConfigFile::State::Missing
                                               ? QStringLiteral("missing")
                                               : QStringLiteral("invalid"));
    if (plan.base)
        config.insert(QStringLiteral("base"), baseJson(*plan.base));
    QJsonArray candidates;
    for (const BaseRef& base : plan.candidates)
        candidates.append(baseJson(base));
    // Every step of the file: the approval is for all of them, whichever run this time.
    QJsonArray steps;
    const auto add = [&](const QList<SetupStep>& section, const bool runs) {
        for (const SetupStep& step : section)
            steps.append(QJsonObject{{QStringLiteral("section"), step.section},
                                     {QStringLiteral("name"), step.name},
                                     {QStringLiteral("command"), step.run},
                                     {QStringLiteral("directory"), step.directory},
                                     {QStringLiteral("runs"), runs}});
    };
    add(plan.config.setup, true);
    add(plan.config.build, plan.build);
    add(plan.config.test, plan.test);
    QJsonObject result{
        {QStringLiteral("worktree_path"), plan.worktree.root},
        {QStringLiteral("repository"), plan.worktree.repository},
        {QStringLiteral("branch"), plan.worktree.branch},
        {QStringLiteral("config"), config},
        {QStringLiteral("base_candidates"), candidates},
        {QStringLiteral("has_setup"), !plan.config.setup.isEmpty()},
        {QStringLiteral("has_build"), !plan.config.build.isEmpty()},
        {QStringLiteral("has_test"), !plan.config.test.isEmpty()},
        {QStringLiteral("build"), plan.build},
        {QStringLiteral("test"), plan.test},
        {QStringLiteral("timeout_minutes"), plan.config.timeoutMinutes},
        {QStringLiteral("runs_on"),
         plan.labels ? QJsonValue(QJsonArray::fromStringList(*plan.labels)) : QJsonValue()},
        {QStringLiteral("steps"), steps},
        {QStringLiteral("files"), QJsonArray::fromStringList(plan.config.files)},
        {QStringLiteral("outputs"), QJsonArray::fromStringList(plan.config.outputs)},
        {QStringLiteral("digest"),
         plan.configState == ConfigFile::State::Found && plan.errorCode != u"config_invalid"
             ? plan.approval.digest()
             : QString()}};
    if (!plan.ok())
        result.insert(QStringLiteral("problem"),
                      QJsonObject{{QStringLiteral("code"), plan.errorCode},
                                  {QStringLiteral("message"), plan.error},
                                  {QStringLiteral("line"), plan.errorLine}});
    return result;
}

} // namespace faifocode::daemon::setup
