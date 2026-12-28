// SPDX-License-Identifier: MPL-2.0
#include "runtime/TeamSddSnapshot.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/sdd/SpecKit.h"
#include "teams/sdd/SpecKitDependencyAdvice.h"

#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>

using namespace faifocode::daemon::teams::sdd;
namespace kit = faifocode::daemon::teams::sdd::spec_kit;

namespace {
const QString feature = QStringLiteral("001-team-spec-kit");
const QString prefix = QStringLiteral("specs/001-team-spec-kit/");
const QString constitution = QStringLiteral(".specify/memory/constitution.md");
const QSet<QString> lanes{"Developer 1", "Developer 2", "Developer 3"};

QString issues(const kit::Feature& result) {
    QStringList messages;
    for (const auto& issue : result.issues)
        messages.append(QStringLiteral("%1:%2 %3 %4")
                            .arg(issue.source.path)
                            .arg(issue.source.line)
                            .arg(issue.id, issue.remedy));
    return messages.join(u'\n');
}
} // namespace

class TeamSpecKitTest : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void readsPilot();
    void comparesAmendmentWorkByStableIds();
    void pinsCheckedGitObjects();
    void reordersByDependenciesThenId();
    void advisesOnBottlenecksAndSharedLanes();
    void boundsLargeDependencyGraphs();
    void rejectsInvalidInputs_data();
    void rejectsInvalidInputs();
    void rejectsMissingAndUnsafeEntries();
    void rejectsFeatureRootEntries();
    void ignoresFencedExamples();

  private:
    QList<Entry> fixture_;
};

void TeamSpecKitTest::comparesAmendmentWorkByStableIds() {
    const auto approved = kit::readFeature(fixture_, feature, lanes);
    QVERIFY2(approved.valid(), qPrintable(issues(approved)));
    auto revised = approved;
    revised.groups[1].source.line += 10;
    const auto moved = kit::describeAmendment(approved, revised, false);
    for (const auto& group : moved.value("groups").toArray())
        QCOMPARE(group.toObject().value("change"), QJsonValue("unchanged"));
    auto removed = revised.groups.takeLast();
    auto& changed = revised.groups.first();
    changed.dependencies.append("amended-prerequisite");
    const auto changedId = changed.id;
    const auto dependentId = revised.groups.at(1).id;
    QVERIFY(revised.groups.at(1).dependencies.contains(changedId));
    const auto removedId = removed.id;
    removed.id = "amended-prerequisite";
    revised.groups.prepend(removed);

    const auto delta = kit::describeAmendment(approved, revised, false);
    QJsonObject changes;
    for (const auto& value : delta.value("groups").toArray()) {
        const auto row = value.toObject();
        changes.insert(row.value("id").toString(), row);
    }
    QCOMPARE(changes.size(), approved.groups.size() + 1);
    QCOMPARE(changes.value(changedId)["change"], QJsonValue("changed"));
    QCOMPARE(changes.value(changedId)["after_dependencies"].toArray().last(),
             QJsonValue("amended-prerequisite"));
    QCOMPARE(changes.value(dependentId)["replacement_dependency"], QJsonValue(changedId));
    QCOMPARE(changes.value(removedId)["change"], QJsonValue("removed"));
    QCOMPARE(changes.value(removed.id)["change"], QJsonValue("added"));
}

void TeamSpecKitTest::advisesOnBottlenecksAndSharedLanes() {
    QList<kit::Group> groups{
        {.id = "A", .lane = "One"},         {.id = "Independent", .lane = "One"},
        {.id = "Separate", .lane = "Two"},  {.id = "C", .dependencies = {"A"}},
        {.id = "B", .dependencies = {"A"}}, {.id = "D", .dependencies = {"B", "C"}},
        {.id = "E", .dependencies = {"A"}}, {.id = "F", .dependencies = {"A"}},
        {.id = "G", .dependencies = {"A"}}, {.id = "H", .dependencies = {"A", "E"}}};
    const auto advice = kit::dependencyAdvice(groups);
    QCOMPARE(advice.value("chain_length"), QJsonValue(3));
    QCOMPARE(advice.value("chain").toArray(), (QJsonArray{"A", "B", "D"}));
    QCOMPARE(advice.value("ready").toArray(), (QJsonArray{"A", "Independent", "Separate"}));
    QCOMPARE(advice.value("ready_lane_count"), QJsonValue(2));
    const auto shared = advice.value("shared_lanes").toArray().first().toObject();
    QCOMPARE(shared.value("lane"), QJsonValue("One"));
    QCOMPARE(shared.value("groups").toArray(), (QJsonArray{"A", "Independent"}));
    const auto blockers = advice.value("blockers").toArray();
    const auto first = blockers.first().toObject();
    QCOMPARE(first.value("group"), QJsonValue("A"));
    QCOMPARE(first.value("direct"), QJsonValue(6));
    QCOMPARE(first.value("indirect"), QJsonValue(1));
    QCOMPARE(first.value("dependents").toArray(), (QJsonArray{"B", "C", "E", "F", "G", "H"}));
    QCOMPARE(blockers.at(1).toObject().value("group"), QJsonValue("B"));
    QCOMPARE(advice.value("review_suggested"), QJsonValue(true));
    std::swap(groups[3], groups[4]);
    QCOMPARE(kit::dependencyAdvice(groups), advice);
    groups.last().dependencies.clear();
    const auto revised = kit::dependencyAdvice(groups);
    QCOMPARE(revised.value("ready_count"), QJsonValue(4));
    QCOMPARE(revised.value("blockers").toArray().first().toObject().value("direct"), QJsonValue(5));
}

void TeamSpecKitTest::boundsLargeDependencyGraphs() {
    QList<kit::Group> groups;
    for (int index = 0; index < 1000; ++index) {
        const auto id = QStringLiteral("G%1").arg(index, 3, 10, QLatin1Char('0'));
        // 24,675 edges and a full 1,000-group chain. Some downstream groups
        // are both direct and reachable through a longer route.
        QStringList prerequisites;
        for (const auto& group : groups.last(qMin(25, index)))
            prerequisites.append(group.id);
        groups.append({.id = id, .lane = "One", .dependencies = prerequisites});
    }
    QBENCHMARK_ONCE {
        const auto advice = kit::dependencyAdvice(groups);
        QCOMPARE(advice.value("chain_length"), QJsonValue(1000));
        QCOMPARE(advice.value("chain").toArray().size(), 8);
        const auto first = advice.value("blockers").toArray().first().toObject();
        QCOMPARE(first.value("direct"), QJsonValue(25));
        QCOMPARE(first.value("indirect"), QJsonValue(974));
    }
    groups.append({.id = "Excess"});
    QCOMPARE(kit::dependencyAdvice(groups).value("state"), QJsonValue("too_large"));
}

void TeamSpecKitTest::initTestCase() {
    const QString root = QString::fromUtf8(FAIFOCODE_SPEC_KIT_SOURCE) + u'/';
    QStringList paths{constitution, "AGENTS.md"};
    QDirIterator tree(root + prefix, QDir::Files, QDirIterator::Subdirectories);
    while (tree.hasNext())
        paths.append(tree.next().sliced(root.size()));
    for (const auto& path : paths) {
        QFile file(root + path);
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
        fixture_.append({path, file.readAll()});
    }
}

void TeamSpecKitTest::pinsCheckedGitObjects() {
    using namespace faifocode::daemon;
    QTemporaryDir repository;
    QVERIFY(repository.isValid());
    const auto git = [&](const QStringList& args) {
        QProcess process;
        process.setWorkingDirectory(repository.path());
        process.start("git",
                      QStringList{"-c", "user.name=Fixture", "-c",
                                  "user.email=test@example.invalid", "-c", "commit.gpgsign=false"} +
                          args);
        if (!process.waitForFinished() || process.exitCode() != 0) {
            QTest::qFail(process.readAllStandardError().constData(), __FILE__, __LINE__);
            return QString{};
        }
        return QString::fromLatin1(process.readAllStandardOutput().trimmed());
    };
    const auto write = [&](const QString& path, const QByteArray& bytes) {
        QFile file(repository.filePath(path));
        QVERIFY(QDir().mkpath(QFileInfo(file).absolutePath()));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(bytes), bytes.size());
    };
    teams::Team team;
    team.id = 1;
    team.repository = repository.path();
    team.integrationBranch = "integration";
    team.planNumber = 1;
    team.planPullRequest = "https://example.invalid/team/shop/pull/42";
    const auto identity = teams::completion::repositoryId(team.planPullRequest);
    for (const auto& lane : lanes)
        team.members.append({.role = teams::role::developer, .lane = lane});

    git({"init", "-b", team.integrationBranch});
    git({"commit", "--allow-empty", "-m", "Base"});
    git({"switch", "-c", team.planBranch()});
    for (const auto& entry : fixture_)
        if (entry.path != "AGENTS.md")
            write(entry.path, entry.bytes);
    git({"add", "."});
    git({"commit", "-m", "Review inputs"});
    const auto head = git({"rev-parse", "HEAD"});
    const auto checked = team_git::readSpecKitSnapshot(team, head, feature);
    QVERIFY2(checked.feature, qPrintable(checked.error));
    QVERIFY2(checked.valid, qPrintable(issues(*checked.feature)));
    QCOMPARE(checked.status.value("dependency_advice").toObject().value("chain_length"),
             QJsonValue(4));
    QCOMPARE(checked.baselines.value("AGENTS.md"), QJsonValue::Null);
    QCOMPARE(checked.artifacts.size(), fixture_.size() - 2);
    team.planSdd = {{"planning_sdd_version", 2},
                    {"revision", 2},
                    {"state", "checked"},
                    {"head", head},
                    {"feature_id", feature},
                    {"repository_id", identity},
                    {"checked_artifacts", checked.artifacts},
                    {"checked_baselines", checked.baselines}};
    git({"switch", team.integrationBranch});
    write("specs/002-other/spec.md", "# Unrelated feature");
    git({"add", "specs"});
    git({"commit", "-m", "Unrelated base change"});
    git({"merge", "--no-ff", team.planBranch()});
    const auto merged = git({"rev-parse", "HEAD"});
    teams::PullRequestFact fact{.state = "merged",
                                .mergeCommit = merged,
                                .headCommit = head,
                                .headBranch = team.planBranch(),
                                .baseBranch = team.integrationBranch,
                                .url = team.planPullRequest,
                                .repositoryId = identity,
                                .fromFork = false,
                                .originRepository = team.repository,
                                .originId = identity};
    const auto check = [&] {
        auto observed = fact;
        team_git::attachSddMerge(team, observed);
        return observed;
    };
    write("AGENTS.md", "# New project rules");
    const auto approved = check();
    QVERIFY2(approved.sddError.isEmpty(), qPrintable(approved.sddError));
    QCOMPARE(approved.sddMerge.value("feature_id"), QJsonValue(feature));
    QCOMPARE(approved.sddMerge.value("artifacts").toObject(), checked.artifacts);
    QCOMPARE(approved.sddMerge.value("baselines").toObject(), checked.baselines);

    git({"add", "AGENTS.md"});
    git({"commit", "-m", "Commit the rule drift"});
    fact.mergeCommit = git({"rev-parse", "HEAD"});
    QCOMPARE(check().sddError, QStringLiteral("snapshot_changed"));
    fact.mergeCommit = QString(40, u'7');
    QCOMPARE(check().sddError, QStringLiteral("missing_commit"));
    fact.mergeCommit = merged;
    team.planSdd.insert("checked_artifacts", QJsonObject{});
    QCOMPARE(check().sddError, QStringLiteral("snapshot_changed"));
}

void TeamSpecKitTest::readsPilot() {
    const auto result = kit::readFeature(fixture_, feature, lanes);
    QVERIFY2(result.valid(), qPrintable(issues(result)));
    QCOMPARE(result.stories.size(), 3);
    QCOMPARE(result.requirements.size(), 9);
    QCOMPARE(result.scenarios.size(), 9);
    QCOMPARE(result.outcomes.size(), 4);
    QCOMPARE(result.groups.size(), 5);
    QCOMPARE(result.coverage.size(), 9);
    QCOMPARE(result.coverage.value("FR-002/AS-002"),
             (QStringList{"T001", "T002", "T003", "T005", "T011"}));
    qsizetype tasks = 0;
    qsizetype verification = 0;
    for (const auto& group : result.groups) {
        tasks += group.tasks.size();
        verification += !group.tasks.last().verification.isEmpty();
    }
    QCOMPARE(tasks, 14);
    QCOMPARE(verification, 5);
    QCOMPARE(result.groups.at(2).dependencies, QStringList{"B"});
    QCOMPARE(result.groups.at(3).dependencies, QStringList{"B"});
    QCOMPARE(result.groups.at(4).dependencies, (QStringList{"C", "D"}));
    const auto source = result.groups.first().tasks.first().source;
    QCOMPARE(source.path, prefix + "tasks.md");
    QCOMPARE(source.line, 10);
    for (const auto& entry : fixture_)
        if (entry.path == source.path)
            QVERIFY(entry.bytes.sliced(source.offset, source.length).startsWith("- [ ] T001"));
}

void TeamSpecKitTest::reordersByDependenciesThenId() {
    auto entries = fixture_;
    for (auto& entry : entries) {
        if (entry.path != prefix + "tasks.md")
            continue;
        const auto a = entry.bytes.indexOf("## A.");
        const auto b = entry.bytes.indexOf("## B.");
        const auto c = entry.bytes.indexOf("## C.");
        const auto d = entry.bytes.indexOf("## D.");
        const auto e = entry.bytes.indexOf("## E.");
        const auto first = entry.bytes.indexOf("- [ ] T001");
        const auto second = entry.bytes.indexOf("- [ ] T002");
        const auto third = entry.bytes.indexOf("- [ ] T003");
        entry.bytes =
            entry.bytes.first(a) + entry.bytes.sliced(e) + "\n" + entry.bytes.sliced(d, e - d) +
            entry.bytes.sliced(c, d - c) + entry.bytes.sliced(b, c - b) +
            entry.bytes.sliced(a, first - a) + entry.bytes.sliced(second, third - second) +
            entry.bytes.sliced(first, second - first) + entry.bytes.sliced(third, b - third);
    }
    std::reverse(entries.begin(), entries.end());
    const auto original = kit::readFeature(fixture_, feature, lanes);
    const auto reordered = kit::readFeature(entries, feature, lanes);
    QVERIFY2(reordered.valid(), qPrintable(issues(reordered)));
    QCOMPARE(reordered.coverage, original.coverage);
    QCOMPARE(reordered.groups.at(0).tasks.at(0).id, QString("T002"));
    for (qsizetype index = 0; index < original.groups.size(); ++index)
        QCOMPARE(reordered.groups.at(index).id, original.groups.at(index).id);
}

void TeamSpecKitTest::rejectsInvalidInputs_data() {
    QTest::addColumn<QString>("file");
    QTest::addColumn<QByteArray>("before");
    QTest::addColumn<QByteArray>("after");
    QTest::addColumn<QString>("diagnostic");
    const auto test = [](const char* name, const char* file, QByteArray before, QByteArray after,
                         const char* diagnostic) {
        QTest::newRow(name) << QString::fromLatin1(file) << before << after
                            << QString::fromLatin1(diagnostic);
    };
    test("question", "spec.md", "- Retain Standard", "- [NEEDS CLARIFICATION] Retain Standard",
         "draft marker");
    test("todo", "plan.md", "Use this feature", "TODO Use this feature", "draft marker");
    test("missing-story-heading", "spec.md", "User Story 1 -", "User Story -",
         "numbered User Story");
    test("wrong-story", "spec.md", "FR-001 [US1]", "FR-001 [US2]", "own story");
    test("requirement-under-edge-cases", "spec.md", "### Edge Cases\n",
         "### Edge Cases\n- FR-099 [US1] Misplaced requirement. Covers AS-001.\n",
         "required spec section");
    test("outcome-before-first-story", "spec.md", "## User Scenarios & Testing\n",
         "## User Scenarios & Testing\n- SC-099 Misplaced outcome. FR-001.\n",
         "required spec section");
    test("missing-story", "tasks.md", "T001 [US1]", "T001 [US9]", "existing user story");
    test("duplicate-scenario", "spec.md", "- AS-003", "- AS-002", "unique ID");
    test("duplicate-task", "tasks.md", "T002 [US1]", "T001 [US1]", "unique T ID");
    test("orphan-task-pair", "tasks.md", "  Covers: FR-002/AS-002", "  Covers: FR-002/AS-004",
         "valid pair");
    test("dangling-outcome", "spec.md", "FR-005, FR-006.", "FR-005, FR-999.",
         "existing requirement");
    test("orphan-scenario", "spec.md", "Covers AS-001.", "Covers AS-002.",
         "scenario with a requirement");
    test("cycle", "tasks.md", "depends_on=-", "depends_on=E", "cycle");
    test("self-cycle", "tasks.md", "depends_on=-", "depends_on=A",
         "distinct existing prerequisite");
    test("unknown-dependency", "tasks.md", "depends_on=-", "depends_on=Z", "existing prerequisite");
    test("unknown-lane", "tasks.md", "lane=\"Developer 1\"", "lane=\"developer 1\"", "exact name");
    test("empty-group-title", "tasks.md", "## A. Reader and Analyze", "##   ", "deliverable title");
    test("displaced-marker", "tasks.md", "\n<!-- team id=A", "\n\n<!-- team id=A",
         "immediately below");
    test("unchecked-quality", "checklists/requirements.md", "- [x] Every", "- [ ] Every",
         "quality item");
    test("missing-task-id", "tasks.md", "T001 [US1]", "[US1]", "unique T ID");
    test("group-criterion-overflow", "tasks.md", "  Verify: Run SDD artifacts",
         QByteArray("  Accept: Extra criterion.\n").repeated(19) + "  Verify: Run SDD artifacts",
         "at most 20");
    QByteArray extraTasks;
    for (int id = 101; id <= 109; ++id)
        extraTasks += "- [ ] T" + QByteArray::number(id) +
                      " [US1] Extra task.\n"
                      "  Covers: FR-002/AS-002\n  Accept: Extra criterion.\n";
    test("step-overflow-after-verify", "tasks.md", "- [ ] T003", extraTasks + "- [ ] T003",
         "at most 12");
}

void TeamSpecKitTest::rejectsInvalidInputs() {
    QFETCH(QString, file);
    QFETCH(QByteArray, before);
    QFETCH(QByteArray, after);
    QFETCH(QString, diagnostic);

    auto entries = fixture_;
    for (auto& entry : entries) {
        if (entry.path != prefix + file)
            continue;
        QVERIFY(entry.bytes.contains(before));
        entry.bytes.replace(before, after);
    }
    const auto result = kit::readFeature(entries, feature, lanes);
    QVERIFY(!result.valid());
    if (QByteArrayView(QTest::currentDataTag()).endsWith("cycle") ||
        QByteArrayView(QTest::currentDataTag()) == "unknown-dependency")
        QCOMPARE(result.dependencyAdvice, (QJsonObject{{"state", "invalid"}}));
    QVERIFY(result.groups.isEmpty());
    QVERIFY(result.coverage.isEmpty());
    QVERIFY2(std::any_of(result.issues.cbegin(), result.issues.cend(),
                         [&](const kit::Issue& issue) {
                             return issue.source.path == prefix + file && issue.source.line > 0 &&
                                    issue.remedy.contains(diagnostic);
                         }),
             qPrintable(issues(result)));
}

void TeamSpecKitTest::rejectsMissingAndUnsafeEntries() {
    auto entries = fixture_;
    entries.removeIf(
        [](const Entry& entry) { return entry.path == constitution || entry.path == "AGENTS.md"; });
    auto result = kit::readFeature(entries, feature, lanes);
    QCOMPARE(result.constitution.presence, Presence::Missing);
    QCOMPARE(result.agents.presence, Presence::Missing);
    QVERIFY(result.specify.valid);
    QVERIFY(result.specify.blocked);
    QVERIFY(result.analyze.blocked);

    const QList<Entry> unsafe{
        {prefix + "link.md", "spec.md", EntryKind::Link},
        {prefix + "submodule", {}, EntryKind::Other},
        {"specs", {}, EntryKind::Link},
        {prefix.toUpper() + "alias.md", "alias"},
        {prefix + "spec.MD", "alias"},
        {prefix + "../unsafe.md", "unsafe"},
        {prefix + "large.md", QByteArray(128 * 1024 + 1, 'a')},
        {prefix + "line.md", QByteArray(4097, 'a')},
        {prefix + "encoding.md", QByteArray::fromHex("ff")},
        {prefix + "checklists/notes.md", "notes"},
    };
    for (const auto& entry : unsafe) {
        auto snapshot = fixture_;
        snapshot.append(entry);
        if (entry.path.endsWith("notes.md"))
            snapshot.append({prefix + "Checklists/other.md", "case alias"});
        result = kit::readFeature(snapshot, feature, lanes);
        QVERIFY2(!result.valid(), qPrintable(entry.path));
        QVERIFY(result.groups.isEmpty());
    }
    QVERIFY(!kit::readFeature(fixture_, "../outside", lanes).valid());
    entries = fixture_;
    entries.removeIf([](const Entry& entry) { return entry.path == "AGENTS.md"; });
    result = kit::readFeature(entries, feature, lanes);
    QVERIFY2(result.valid(), qPrintable(issues(result)));
    QCOMPARE(result.agents.presence, Presence::Missing);
}

void TeamSpecKitTest::rejectsFeatureRootEntries() {
    const auto root = QStringLiteral("specs/") + feature;
    for (const auto kind : {EntryKind::Link, EntryKind::Regular}) {
        auto entries = fixture_;
        entries.append({root, {}, kind});
        const auto result = kit::readFeature(entries, feature, lanes);
        QVERIFY(!result.valid());
        QVERIFY(result.groups.isEmpty());
        QVERIFY2(std::any_of(result.issues.cbegin(), result.issues.cend(),
                             [&](const auto& issue) {
                                 return issue.source.path == root &&
                                        issue.remedy.contains(
                                            QStringLiteral("tree ancestors without links"));
                             }),
                 qPrintable(issues(result)));
    }
}

void TeamSpecKitTest::ignoresFencedExamples() {
    auto entries = fixture_;
    for (auto& entry : entries)
        if (entry.path == prefix + "tasks.md")
            entry.bytes +=
                "\n~~~md\n## B. Example\n<!-- team id=A lane=\"No lane\" depends_on=A -->\n"
                "- [ ] T001 [US0] TODO [NEEDS CLARIFICATION]\n~~~\n<!-- TODO -->\n";
    const auto result = kit::readFeature(entries, feature, lanes);
    QVERIFY2(result.valid(), qPrintable(issues(result)));
}

QTEST_GUILESS_MAIN(TeamSpecKitTest)
#include "TeamSpecKitTest.moc"
