// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "teams/sdd/Artifacts.h"

#include <QJsonObject>

namespace faifocode::daemon::teams::sdd::spec_kit {

struct Issue {
    Source source;
    QString id;
    QString remedy;
};

struct Story {
    QString title;
    QString priority;
    QString independentTest;
    Source source;
};

struct Statement {
    QString text;
    Source source;
    QString story;
    QStringList references;
};

struct Task {
    QString id;
    QString story;
    QString title;
    Source source;
    bool parallel = false;
    Source coverageSource;
    QStringList covers;
    QStringList acceptance;
    QList<Source> acceptanceSources;
    QString verification;
    Source verificationSource;
};

struct Group {
    QString id;
    QString title;
    QString lane;
    Source source;
    QStringList dependencies;
    QList<Task> tasks;
};

struct Feature {
    Status constitution;
    Status agents;
    Status specify;
    Status plan;
    Status checklist;
    Status tasks;
    Status analyze;
    QMap<QString, Story> stories;
    QMap<QString, Statement> scenarios;
    QMap<QString, Statement> requirements;
    QMap<QString, Statement> outcomes;
    QList<Group> groups;
    QJsonObject dependencyAdvice;
    QMap<QString, QStringList> coverage; // FR/AS pair -> all source task IDs.
    QList<Issue> issues;

    [[nodiscard]] bool valid() const { return analyze.valid && !analyze.blocked; }
};

[[nodiscard]] bool validFeatureId(const QString& id);

// Supply the complete selected subtree, project rules and conflicting ancestors
// or aliases from a single immutable Git snapshot. Other features are outside
// this projection. The caller owns Git acquisition, identity and approval.
[[nodiscard]] Feature readFeature(const QList<Entry>& snapshot, const QString& featureId,
                                  const QSet<QString>& lanes);

[[nodiscard]] Validation describeHandoff(const Feature& feature);
// Compare stable IDs and work semantics independently of source paths and line offsets.
[[nodiscard]] QJsonObject describeAmendment(const Feature& approved, const Feature& proposed,
                                            bool projectRulesChanged);

} // namespace faifocode::daemon::teams::sdd::spec_kit
