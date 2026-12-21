#include "setup/SetupPlan.h"

#include <QJsonArray>

namespace faifocode::daemon::setup {
namespace {
QString stateName(const PlanFile::State state) {
    switch (state) {
    case PlanFile::State::Present:
        return QStringLiteral("present");
    case PlanFile::State::Ignored:
        return QStringLiteral("ignored");
    case PlanFile::State::Absent:
        break;
    }
    return QStringLiteral("absent");
}
} // namespace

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
    QJsonArray steps;
    for (int i = 0; i < plan.steps.size() && i < plan.directories.size(); ++i)
        steps.append(QJsonObject{{QStringLiteral("section"), plan.steps.at(i).section},
                                 {QStringLiteral("name"), plan.steps.at(i).name},
                                 {QStringLiteral("command"), plan.steps.at(i).run},
                                 {QStringLiteral("directory"), plan.directories.at(i)}});
    QJsonArray files;
    for (const PlanFile& file : plan.files) {
        QJsonArray used;
        for (const int step : file.steps)
            used.append(step);
        files.append(QJsonObject{{QStringLiteral("path"), file.path},
                                 {QStringLiteral("state"), stateName(file.state)},
                                 {QStringLiteral("sha256"), file.sha256},
                                 {QStringLiteral("steps"), used},
                                 {QStringLiteral("input"), file.input}});
    }
    QJsonObject result{
        {QStringLiteral("worktree_path"), plan.worktree.root},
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
        {QStringLiteral("files"), files},
        {QStringLiteral("digest"), plan.digest}};
    if (!plan.ok())
        result.insert(QStringLiteral("problem"),
                      QJsonObject{{QStringLiteral("code"), plan.errorCode},
                                  {QStringLiteral("message"), plan.error},
                                  {QStringLiteral("line"), plan.errorLine}});
    return result;
}

} // namespace faifocode::daemon::setup
