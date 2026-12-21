// What an approval and a finished setup are for: the facts of a plan as one digest each.
#include "setup/SetupPlan.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>

namespace faifocode::daemon::setup {
namespace {
QString digestOf(const QJsonObject& facts) {
    return QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(facts).toJson(QJsonDocument::Compact),
                                 QCryptographicHash::Sha256)
            .toHex());
}
} // namespace

void sealPlan(SetupPlan& plan) {
    const int setups = plan.setupSteps();
    // What the setup may make itself does not decide whether it finished.
    const auto ofSetup = [&](const auto& fact) {
        return !fact.product &&
               (fact.input || std::any_of(fact.steps.cbegin(), fact.steps.cend(),
                                          [&](const int s) { return s < setups; }));
    };
    QJsonArray steps;
    QJsonArray setupSteps;
    for (int i = 0; i < plan.steps.size(); ++i) {
        const SetupStep& step = plan.steps.at(i);
        const QJsonObject facts{{QStringLiteral("section"), step.section},
                                {QStringLiteral("name"), step.name},
                                {QStringLiteral("run"), step.run},
                                {QStringLiteral("directory"), plan.directories.at(i)}};
        steps.append(facts);
        if (i < setups)
            setupSteps.append(facts);
    }
    QJsonArray files;
    QJsonArray setupFiles;
    for (const PlanFile& file : plan.files) {
        const QJsonObject facts{{QStringLiteral("path"), file.path},
                                {QStringLiteral("state"), static_cast<int>(file.state)},
                                {QStringLiteral("sha256"), file.sha256}};
        files.append(facts);
        if (ofSetup(file))
            setupFiles.append(facts);
    }
    QJsonArray links;
    QJsonArray setupLinks;
    for (const PlanLink& link : plan.links) {
        const QJsonObject facts{{QStringLiteral("path"), link.path},
                                {QStringLiteral("real"), link.real}};
        links.append(facts);
        if (ofSetup(link))
            setupLinks.append(facts);
    }
    const QJsonArray outputs = QJsonArray::fromStringList(plan.config.outputs);
    plan.setupKey = digestOf({{QStringLiteral("format"), 3},
                              {QStringLiteral("inputs"), plan.inputs},
                              {QStringLiteral("identity"), plan.worktree.identity},
                              {QStringLiteral("steps"), setupSteps},
                              {QStringLiteral("files"), setupFiles},
                              {QStringLiteral("links"), setupLinks},
                              {QStringLiteral("outputs"), outputs}});
    plan.digest = digestOf(
        {{QStringLiteral("format"), 3},
         {QStringLiteral("content"), plan.content},
         {QStringLiteral("repository"), plan.worktree.repository},
         {QStringLiteral("worktree"), plan.worktree.root},
         {QStringLiteral("identity"), plan.worktree.identity},
         {QStringLiteral("ref"), plan.base->ref},
         {QStringLiteral("config"), plan.configBlob},
         {QStringLiteral("timeout"), plan.config.timeoutMinutes},
         {QStringLiteral("steps"), steps},
         {QStringLiteral("files"), files},
         {QStringLiteral("links"), links},
         {QStringLiteral("outputs"), outputs},
         {QStringLiteral("runner"),
          plan.labels ? QJsonValue(QJsonArray::fromStringList(*plan.labels)) : QJsonValue(false)}});
}

} // namespace faifocode::daemon::setup
