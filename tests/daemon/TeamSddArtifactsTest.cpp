#include "runtime/TeamSddSnapshot.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/sdd/Artifacts.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>

using namespace faifocode::daemon::teams::sdd;

namespace {
const auto change = QStringLiteral("task-filter");
const auto root = QStringLiteral("openspec/changes/task-filter/");
const auto delta = QStringLiteral("specs/task-filter/spec.md");
const auto baseline = QStringLiteral("openspec/specs/task-filter/spec.md");
const QSet<QString> lanes{QStringLiteral("Developer 1"), QStringLiteral("Developer 2")};

bool atPath(const Validation& result, const QString& path) {
    return std::any_of(result.artifacts.diagnostics.begin(), result.artifacts.diagnostics.end(),
                       [&](const Diagnostic& issue) { return issue.source.path == path; });
}
} // namespace

class TeamSddArtifactsTest : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void mapsTaskFilter();
    void archivesOnlyEvidencedItems();
    void appliesArchiveDeltaWithoutDiscardingUnknownText();
    void readsOnlyTheHostMergeAndApprovedHead();
    void missingDocuments_data();
    void missingDocuments();
    void rejectsIndependentErrors_data();
    void rejectsIndependentErrors();
    void checksBaselineOperations();
    void checksCapabilityBoundaries();
    void ignoresExamplesAcrossMarkdownVariants_data();
    void ignoresExamplesAcrossMarkdownVariants();
    void preservesBytesAndStableIds();
    void refusesUnsafeSnapshots_data();
    void refusesUnsafeSnapshots();
    void boundsSnapshot();

  private:
    QList<Entry> example;
};

void TeamSddArtifactsTest::initTestCase() {
    QFile file(QString::fromUtf8(FAIFOCODE_SDD_CONTRACT));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto content = file.readAll().replace("\r\n", "\n");
    const QList<QString> paths{QStringLiteral("proposal.md"), QStringLiteral("design.md"), delta,
                               QStringLiteral("tasks.md")};
    qsizetype cursor = 0;
    for (const auto& path : paths) {
        const auto opening = content.indexOf("```markdown\n", cursor);
        QVERIFY(opening >= 0);
        const auto start = opening + QByteArrayView("```markdown\n").size();
        const auto finish = content.indexOf("\n```", start);
        QVERIFY(finish > start);
        example.append({root + path, content.sliced(start, finish - start + 1)});
        cursor = finish + 4;
    }
}

void TeamSddArtifactsTest::mapsTaskFilter() {
    const auto result = validateArtifacts(example, change, lanes);
    for (const auto& issue : result.artifacts.diagnostics)
        qWarning().noquote() << issue.source.path << issue.source.line << issue.message;
    QVERIFY(result.artifacts.diagnostics.isEmpty());
    QVERIFY(result.artifacts.proposal.valid);
    QVERIFY(result.artifacts.design.valid);
    QVERIFY(result.artifacts.specs.valid);
    QVERIFY(result.artifacts.tasks.valid);
    QCOMPARE(result.deliverables.size(), 2);
    const auto& logic = result.deliverables[0];
    const auto& board = result.deliverables[1];
    QCOMPARE(board.id, QStringLiteral("board"));
    QCOMPARE(board.dependencies, QStringList{QStringLiteral("logic")});
    QCOMPARE(board.steps.size(), 2);
    QCOMPARE(board.steps.last().itemIds, QStringList{QStringLiteral("control")});
    QVERIFY(board.steps.last().verify);
    QCOMPARE(logic.id, QStringLiteral("logic"));
    QCOMPARE(logic.steps.size(), 2);
    QCOMPARE(logic.steps.first().itemIds, QStringList{QStringLiteral("predicate")});
    QCOMPARE(logic.steps.last().itemIds, QStringList{QStringLiteral("order-test")});
    QVERIFY(logic.steps.last().verify);
}

void TeamSddArtifactsTest::archivesOnlyEvidencedItems() {
    auto snapshot = example;
    auto& checklist = snapshot.last();
    checklist.bytes.prepend("<!-- An example checkbox: [ ] -->\n");
    checklist.bytes.replace("\n", "\r\n");
    const auto plan = validateArtifacts(snapshot, change, lanes);
    const QSet<QString> ids{"predicate", "order-test", "control"};
    const auto edited = archiveChecklist(checklist, plan.artifacts, ids);
    QVERIFY(edited);
    auto expected = checklist.bytes;
    expected.replace("- [ ] ", "- [x] ");
    QCOMPARE(*edited, expected);
    QVERIFY(!archiveChecklist(checklist, plan.artifacts, {"predicate", "order-test"}));
    QVERIFY(!archiveChecklist(checklist, plan.artifacts, ids + QSet<QString>{"unknown"}));
    checklist.bytes = *edited;
    QVERIFY(!archiveChecklist(checklist, plan.artifacts, ids));
}

void TeamSddArtifactsTest::appliesArchiveDeltaWithoutDiscardingUnknownText() {
    const QByteArray prefix = "# Filter\r\n\r\n## Purpose\r\n\r\n"
                              "Keep this purpose.\r\n<!-- Keep these bytes. -->\r\n\r\n"
                              "## Requirements\r\n\r\n";
    const QByteArray existing = "### Requirement: First\r\n<!-- sdd req first -->\r\n"
                                "The board SHALL filter entries.\r\n"
                                "#### Scenario: Open\r\n<!-- sdd scenario open -->\r\n"
                                "- **WHEN** opened\r\n- **THEN** filter\r\n\r\n";
    const QByteArray retired = "### Requirement: Second\r\n<!-- sdd req second -->\r\n"
                               "The board SHALL keep a toggle.\r\n"
                               "#### Scenario: Old\r\n<!-- sdd scenario old -->\r\n"
                               "- **WHEN** opened\r\n- **THEN** show the toggle\r\n";
    const Entry delta{
        "delta.md", "## MODIFIED Requirements\n\n### Requirement: Renamed\n<!-- sdd req first -->\n"
                    "The board SHALL preserve ordering.\n"
                    "#### Scenario: Open\n<!-- sdd scenario open -->\n"
                    "- **WHEN** opened\n- **THEN** preserve ordering\n\n"
                    "## REMOVED Requirements\n\n### Requirement: Second\n<!-- sdd req second -->\n"
                    "Reason: The toggle was retired.\n"
                    "#### Scenario: Migration\n<!-- sdd scenario old -->\n"
                    "- **WHEN** upgraded\n- **THEN** hide the toggle\n"};
    Entry spec{"spec.md", prefix + existing + retired};
    const auto updated = applySpecDelta(spec, delta, "task-filter");
    QVERIFY(updated);
    QVERIFY(updated->startsWith(prefix));
    QVERIFY(updated->contains("### Requirement: Renamed\r\n"));
    QVERIFY(!updated->contains("### Requirement: Second"));
    spec.bytes = prefix + existing + "<!-- Hand-written migration detail. -->\r\n" + retired;
    QVERIFY(!applySpecDelta(spec, delta, "task-filter"));
    spec.bytes = prefix + existing;
    QVERIFY(!applySpecDelta(spec, delta, "task-filter"));
}

void TeamSddArtifactsTest::readsOnlyTheHostMergeAndApprovedHead() {
    using namespace faifocode::daemon;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto git = [&](QStringList args) {
        QProcess process;
        process.setWorkingDirectory(directory.path());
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
    teams::Team team;
    team.id = 2;
    team.repository = directory.path();
    team.integrationBranch = "integration";
    team.planning = true;
    team.planningByPullRequest = true;
    team.planNumber = 3;
    team.planPullRequest = "https://example.invalid/team/shop/pull/42";
    const auto identity = teams::completion::repositoryId(team.planPullRequest);
    for (const auto& lane : lanes)
        team.members.append({.role = teams::role::developer, .lane = lane});

    git({"init", "-b", "integration"});
    git({"remote", "add", "origin", "https://example.invalid/team/shop.git"});
    git({"commit", "--allow-empty", "-m", "Base"});
    git({"switch", "-c", team.planBranch()});
    for (const auto& entry : example) {
        QFile file(directory.filePath(entry.path));
        QVERIFY(QDir().mkpath(QFileInfo(file).absolutePath()));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(entry.bytes), entry.bytes.size());
    }
    git({"add", "--", "openspec"});
    git({"commit", "-m", "Approved plan"});
    const auto head = git({"rev-parse", "HEAD"});
    team.planSdd = {{"revision", 2},
                    {"state", "checked"},
                    {"head", head},
                    {"change_id", change},
                    {"repository_id", identity}};
    git({"switch", "integration"});
    git({"merge", "--no-ff", team.planBranch()});
    const auto merge = git({"rev-parse", "HEAD"});
    teams::PullRequestFact fact{.state = "merged",
                                .mergeCommit = merge,
                                .headCommit = head,
                                .headBranch = team.planBranch(),
                                .baseBranch = team.integrationBranch,
                                .url = team.planPullRequest,
                                .repositoryId = identity,
                                .fromFork = false,
                                .originRepository = team.repository,
                                .originId = identity};

    // Neither dirty content nor a later commit can replace the exact merged tree.
    QFile later(directory.filePath(root + "proposal.md"));
    QVERIFY(later.open(QIODevice::Append));
    QVERIFY(later.write("\n<!-- separate edit -->\n") > 0);
    later.close();
    git({"commit", "-am", "Later edit"});
    const auto different = git({"rev-parse", "HEAD"});
    team_git::attachSddMerge(team, fact);
    QVERIFY2(fact.sddError.isEmpty(), qPrintable(fact.sddError));
    QCOMPARE(fact.sddMerge.value("baselines").toObject().value(baseline), QJsonValue::Null);
    QCOMPARE(fact.sddMerge.value("artifacts").toObject().size(), 4);
    auto changed = fact;
    changed.sddMerge = {};
    changed.mergeCommit = different;
    team_git::attachSddMerge(team, changed);
    QCOMPARE(changed.sddError, QStringLiteral("snapshot_changed"));
    QVERIFY(changed.sddMerge.isEmpty());

    changed.sddError.clear();
    changed.mergeCommit = QString(40, u'7');
    team_git::attachSddMerge(team, changed);
    QCOMPARE(changed.sddError, QStringLiteral("missing_commit"));
    QVERIFY(changed.sddMerge.isEmpty());

    // Recovery can verify an older branch name, but only a manually ended round,
    // and only against the same host repository, checked head, and integration tree.
    auto ended = team;
    ended.planning = false;
    ended.planSdd.insert("state", "ended_manually");
    auto recovered = fact;
    recovered.headBranch = "previous/planning-branch";
    QCOMPARE(team_git::attachRecoveredSddMerge(ended, recovered), QString("missing_check"));
    QVERIFY(recovered.sddMerge.isEmpty());
    ended.planSdd.insert("manual_end_source",
                         QJsonObject{{"integration_branch", team.integrationBranch}});
    QCOMPARE(team_git::attachRecoveredSddMerge(ended, recovered), QString{});
    QCOMPARE(recovered.sddMerge.value("branch"), QJsonValue(recovered.headBranch));
    auto rejected = recovered;
    rejected.baseBranch = "other-base";
    QCOMPARE(team_git::attachRecoveredSddMerge(ended, rejected), QStringLiteral("wrong_base"));
    QVERIFY(rejected.sddMerge.isEmpty());
    rejected = recovered;
    rejected.headCommit = different;
    QCOMPARE(team_git::attachRecoveredSddMerge(ended, rejected), QStringLiteral("wrong_head"));
    QVERIFY(rejected.sddMerge.isEmpty());
    rejected = recovered;
    rejected.mergeCommit = different;
    QCOMPARE(team_git::attachRecoveredSddMerge(ended, rejected),
             QStringLiteral("snapshot_changed"));
    QVERIFY(rejected.sddMerge.isEmpty());
    ended.planSdd.insert("state", "cancelled");
    QCOMPARE(team_git::attachRecoveredSddMerge(ended, recovered),
             QStringLiteral("round_not_recoverable"));
    QVERIFY(recovered.sddMerge.isEmpty());

    auto round = fact.sddMerge;
    const QString archive = "openspec/changes/archive/2026-12-26-task-filter";
    round.insert("archive", QJsonObject{{"path", archive}, {"date", "2026-12-26"}});
    const QSet<QString> items{"predicate", "order-test", "control"};
    QCOMPARE(team_git::planSddArchive(team, round, different, items).error,
             QStringLiteral("snapshot_changed"));
    QCOMPARE(team_git::planSddArchive(team, round, merge, {"predicate"}).error,
             QStringLiteral("archive_missing_item_evidence"));
    git({"switch", "-c", "archive-task", merge});
    const auto plan = team_git::planSddArchive(team, round, merge, items);
    QVERIFY2(plan.error.isEmpty(), qPrintable(plan.error));
    QCOMPARE(plan.edits.size(), 9);
    QVERIFY(QDir().mkdir(directory.filePath(archive).section('/', 0, -2)));
    QVERIFY(QDir().mkdir(directory.filePath(archive)));
    QCOMPARE(team_git::writeSddArchive(directory.path(), plan, false),
             QStringLiteral("archive_path_exists"));
    QVERIFY(QDir().rmdir(directory.filePath(archive)));
    // An interrupted writer has installed one exact destination and kept the originals.
    QVERIFY(QDir().mkpath(directory.filePath(archive)));
    QFile copied(directory.filePath(archive + "/proposal.md"));
    QVERIFY(copied.open(QIODevice::WriteOnly));
    const auto proposal = *plan.edits.value(archive + "/proposal.md").after;
    QCOMPARE(copied.write(proposal), proposal.size());
    copied.close();
    QCOMPARE(team_git::writeSddArchive(directory.path(), plan, true), QString{});
    QCOMPARE(team_git::writeSddArchive(directory.path(), plan, true), QString{});
    git({"add", "-A", "--", "openspec"});
    git({"commit", "-m", "Archive task-filter"});
    const auto closure = git({"rev-parse", "HEAD"});
    QCOMPARE(team_git::verifySddArchiveTree(team.repository, closure, plan), QString{});
    QCOMPARE(team_git::verifySddArchiveCommit(team.repository, merge, closure, plan), QString{});
    QVERIFY(git({"show", closure + ":" + baseline}).contains("## Purpose"));
    QCOMPARE(git({"show", closure + ":" + archive + "/tasks.md"}).count("- [x] "), 3);
    QVERIFY(!team_git::verifySddArchiveTree(team.repository, merge, plan).isEmpty());
    QFile extra(directory.filePath("unrelated.md"));
    QVERIFY(extra.open(QIODevice::WriteOnly));
    QVERIFY(extra.write("Unrelated") > 0);
    extra.close();
    git({"add", "unrelated.md"});
    git({"commit", "-m", "Unrelated change"});
    QCOMPARE(
        team_git::verifySddArchiveCommit(team.repository, merge, git({"rev-parse", "HEAD"}), plan),
        QStringLiteral("archive_tree_changed"));
}

void TeamSddArtifactsTest::missingDocuments_data() {
    QTest::addColumn<int>("index");
    for (int index = 0; index != example.size(); ++index)
        QTest::addRow("%d", index) << index;
}

void TeamSddArtifactsTest::missingDocuments() {
    QFETCH(int, index);
    auto snapshot = example;
    const auto missing = snapshot.takeAt(index);
    const auto result = validateArtifacts(snapshot, change, lanes);
    const auto& artifacts = result.artifacts;
    const QList<Status> statuses{artifacts.proposal, artifacts.design, artifacts.specs,
                                 artifacts.tasks};
    QCOMPARE(statuses[index].presence, Presence::Missing);
    QVERIFY(!statuses[index].valid);
    QCOMPARE(artifacts.design.blocked, index == 0);
    QCOMPARE(artifacts.specs.blocked, index == 0);
    QCOMPARE(artifacts.tasks.blocked, index != 3);
    QVERIFY(result.deliverables.isEmpty());
    QVERIFY(atPath(result, missing.path));
    if (index == 0) {
        QCOMPARE(artifacts.deltas.value(QStringLiteral("task-filter")).presence, Presence::Present);
        QVERIFY(artifacts.tasks.valid);
    }
}

void TeamSddArtifactsTest::rejectsIndependentErrors_data() {
    QTest::addColumn<int>("index");
    QTest::addColumn<QByteArray>("before");
    QTest::addColumn<QByteArray>("after");
    QTest::addColumn<int>("diagnosticIndex");
    const auto add = [](const char* name, int index, const char* before, const char* after,
                        int diagnosticIndex) {
        QTest::newRow(name) << index << QByteArray(before) << QByteArray(after) << diagnosticIndex;
    };
    add("invalid-proposal", 0, "## Why", "## Because", 0);
    add("unknown-operation", 2, "ADDED Requirements", "RENAMED Requirements", 2);
    add("duplicate-requirement", 2, "sdd req clear", "sdd req filter", 2);
    add("duplicate-scenario", 2, "### Requirement: Clear the filter",
        "#### Scenario: Another mixed state\n<!-- sdd scenario mixed -->\n- **WHEN** A\n- **THEN** "
        "B\n\n### Requirement: Clear the filter",
        2);
    add("no-normative-prose", 2, " SHALL ", " `SHALL` ", 2);
    add("comment-cannot-supply-normative-prose", 2, " SHALL ", " <!-- MUST retain --> ", 2);
    add("no-when", 2, "**WHEN**", "**IF**", 2);
    add("no-then", 2, "**THEN**", "**ELSE**", 2);
    add("wrong-parent", 3, "clear/restore", "filter/restore", 3);
    add("uncovered", 3, "clear/restore", "filter/mixed", 2);
    add("duplicate-item", 3, "item control", "item predicate", 3);
    add("duplicate-deliverable", 3, "deliverable board", "deliverable logic", 3);
    add("missing-lane", 3, " lane=\"Developer 2\"", "", 3);
    add("unknown-lane", 3, "Developer 2", "Developer 3", 3);
    add("case-sensitive-lane", 3, "Developer 2", "developer 2", 3);
    add("unknown-dependency", 3, "depends_on=logic", "depends_on=missing", 3);
    add("self-dependency", 3, "depends_on=logic", "depends_on=board", 3);
    add("repeated-dependency", 3, "depends_on=logic", "depends_on=logic,logic", 3);
    add("cycle", 3, "lane=\"Developer 1\"", "lane=\"Developer 1\" depends_on=board", 3);
    add("missing-verify", 3, " kind=verify", "", 3);
    add("mixed-verify", 3, "covers=clear/restore", "covers=clear/restore kind=verify", 3);
    add("verify-before-last", 3, "covers=filter/mixed -->", "covers=filter/mixed kind=verify -->",
        3);
    add("unknown-marker", 3, "kind=verify", "kind=review", 3);
    add("unknown-attr", 3, "item control ", "item control dispatch=yes ", 3);
    add("ambiguous-indent", 3, "- [ ] 2.1", "  - [ ] 2.1", 3);
    add("unknown-html-block", 3, "## 2.", "<details>\n## 2.", 3);
    add("unclosed-fence", 3, "## 2.", "```md\n## 2.", 3);
    add("unclosed-comment", 3, "## 2.", "<!-- example\n## 2.", 3);
    add("second-comment-hides-deliverable", 3, "## 2.", "<!-- note --> <!-- commented out\n## 2.",
        3);
    add("second-comment-hides-shall", 2, " SHALL ", " <!-- note --> <!-- SHALL ", 2);
    add("nested-comment", 3, "## 2.", "<!-- example\n<!-- nested -->\n## 2.", 3);
    add("multiple-closed-comments", 3, "## 2.", "<!-- note --> <!-- another -->\n## 2.", 3);
    for (const QByteArray& bullet : {QByteArray("* "), QByteArray("+ "), QByteArray("-  "),
                                     QByteArray("-\t"), QByteArray("1. "), QByteArray("1) ")}) {
        const auto tag = bullet.toHex();
        for (const QByteArray& clause : {QByteArray("Accept"), QByteArray("Verify")}) {
            const auto label = clause.toLower() + "-alternate-bullet-" + tag;
            const auto text = QByteArray("  ") + bullet + clause + ": An extra criterion.";
            add(label, 3,
                "  - Verify: Exercise the clear action with the keyboard on the empty result.",
                "  - Verify: Exercise the clear action with the keyboard on the empty result.\n" +
                    text,
                3);
        }
        if (!bullet.startsWith("- ")) {
            for (const QByteArray& clause : {QByteArray("WHEN"), QByteArray("THEN")}) {
                const auto label = clause.toLower() + "-alternate-bullet-" + tag;
                const auto text = bullet + "**" + clause + "** An extra assertion.";
                add(label, 2, "### Requirement: Clear the filter",
                    text + "\n\n### Requirement: Clear the filter", 2);
            }
        }
    }
    add("missing-accept", 3, "  - Accept: Clearing Open restores B.\n", "", 3);
}

void TeamSddArtifactsTest::rejectsIndependentErrors() {
    QFETCH(int, index);
    QFETCH(QByteArray, before);
    QFETCH(QByteArray, after);
    QFETCH(int, diagnosticIndex);
    auto snapshot = example;
    QVERIFY(snapshot[index].bytes.contains(before));
    snapshot[index].bytes.replace(before, after);
    const auto result = validateArtifacts(snapshot, change, lanes);
    QVERIFY(result.deliverables.isEmpty());
    QVERIFY(atPath(result, snapshot[diagnosticIndex].path));
}

void TeamSddArtifactsTest::checksBaselineOperations() {
    auto snapshot = example;
    const auto original = snapshot[2].bytes;
    const auto split = original.indexOf("### Requirement: Clear the filter");
    QVERIFY(split > 0);
    auto existing = original.sliced(original.indexOf("### Requirement: Filter"),
                                    split - original.indexOf("### Requirement: Filter"));
    snapshot.append({baseline, "## Purpose\nShow open work.\n\n## Requirements\n\n" + existing});
    QVERIFY(atPath(validateArtifacts(snapshot, change, lanes),
                   snapshot[2].path)); // Add an existing ID.

    snapshot[2].bytes = original.first(split)
                            .replace("ADDED Requirements", "MODIFIED Requirements")
                            .replace("Filter by completion", "Keep task order") +
                        "## ADDED Requirements\n\n" + original.sliced(split);
    QCOMPARE(validateArtifacts(snapshot, change, lanes).deliverables.size(), 2);
    snapshot[2]
        .bytes.replace("MODIFIED Requirements", "REMOVED Requirements")
        .replace("The filter SHALL retain open tasks in their original order.",
                 "Reason: The view no longer uses a filter.");
    QCOMPARE(validateArtifacts(snapshot, change, lanes).deliverables.size(), 2);
    snapshot[2].bytes.replace("Reason:", "Note:");
    QVERIFY(atPath(validateArtifacts(snapshot, change, lanes), snapshot[2].path));

    snapshot[2].bytes.replace("Note:", "Reason:");
    snapshot.last().bytes.replace("<!-- sdd req filter -->", "<!-- legacy name only -->");
    QVERIFY(atPath(validateArtifacts(snapshot, change, lanes), baseline));
    snapshot.removeLast();
    QVERIFY(atPath(validateArtifacts(snapshot, change, lanes), snapshot[2].path));
}

void TeamSddArtifactsTest::checksCapabilityBoundaries() {
    auto snapshot = example;
    auto extra = snapshot[2];
    extra.path = root + QStringLiteral("specs/board-display/spec.md");
    snapshot.append(extra);
    QVERIFY(atPath(validateArtifacts(snapshot, change, lanes), extra.path));

    snapshot[0].bytes.append("- board-display\n");
    const auto duplicate = validateArtifacts(snapshot, change, lanes);
    QVERIFY(duplicate.deliverables.isEmpty());
    QVERIFY(!duplicate.artifacts.specs.valid);
    QVERIFY(atPath(duplicate, snapshot[2].path)); // The ordered second capability repeats the IDs.

    snapshot.removeLast();
    const auto missing = validateArtifacts(snapshot, change, lanes);
    QCOMPARE(missing.artifacts.deltas.value(QStringLiteral("board-display")).presence,
             Presence::Missing);
    QVERIFY(missing.artifacts.tasks.blocked);
    QVERIFY(atPath(missing, extra.path));
}

void TeamSddArtifactsTest::ignoresExamplesAcrossMarkdownVariants_data() {
    QTest::addColumn<QByteArray>("newline");
    QTest::addColumn<QByteArray>("fence");
    QTest::addColumn<bool>("breakMarker");
    for (const QByteArray& newline : {QByteArray("\n"), QByteArray("\r\n")}) {
        for (const QByteArray& fence : {QByteArray("```"), QByteArray("~~~~")}) {
            for (const bool breakMarker : {false, true})
                QTest::addRow("%s-%s-%d", newline.size() == 1 ? "lf" : "crlf", fence.data(),
                              int(breakMarker))
                    << newline << fence << breakMarker;
        }
    }
}

void TeamSddArtifactsTest::ignoresExamplesAcrossMarkdownVariants() {
    QFETCH(QByteArray, newline);
    QFETCH(QByteArray, fence);
    QFETCH(bool, breakMarker);
    auto snapshot = example;
    QByteArray fake = "## REMOVED Requirements\n### Requirement: Example\n"
                      "<!-- sdd req fake -->\nThe fixture MUST ignore this example.\n";
    snapshot[2].bytes.prepend(fence + "markdown\n" + fake + fence + "\n");
    if (breakMarker)
        snapshot[2].bytes.replace("<!-- sdd req filter -->", "<!-- sdd req filter\n-->");
    for (auto& entry : snapshot)
        entry.bytes.replace("\n", newline);
    const auto result = validateArtifacts(snapshot, change, lanes);
    QCOMPARE(result.deliverables.size(), breakMarker ? 0 : 2);
    if (breakMarker)
        QVERIFY(atPath(result, snapshot[2].path));
}

void TeamSddArtifactsTest::preservesBytesAndStableIds() {
    auto snapshot = example;
    const auto divider = snapshot[3].bytes.indexOf("## 2.");
    QVERIFY(divider > 0);
    auto reordered = snapshot[3].bytes.sliced(divider) + "\n" + snapshot[3].bytes.first(divider);
    reordered.replace("## 1.", "## 99.").replace("## 2.", "## 91.");
    reordered.replace("1.1 Implement the predicate.", "99.1 Implémenter le prédicat.");
    reordered.replace("- [ ] 99.1", "- [x] 99.1");
    reordered.replace("99.1 Implémenter le prédicat.", "99.1 404 Implémenter le prédicat.");
    reordered.prepend("# Tasks\n\n<!-- ignored\n## 6. Fake\n-->\n~~~md\n## 8. Fake\n<!-- sdd item "
                      "bad -->\n~~~\n");
    reordered.append("\nUnrelated prose with <!-- its comment --> and UTF-8.\n");
    reordered.replace("\n", "\r\n");
    snapshot[3].bytes = reordered;
    std::reverse(snapshot.begin(), snapshot.end());
    const auto result = validateArtifacts(snapshot, change, lanes);
    QCOMPARE(result.deliverables.size(), 2);
    QCOMPARE(result.deliverables[0].id, QStringLiteral("logic"));
    QCOMPARE(result.deliverables[1].id, QStringLiteral("board"));
    QCOMPARE(result.deliverables[0].steps[0].itemIds, QStringList{QStringLiteral("predicate")});
    QCOMPARE(result.deliverables[0].steps[0].title, QStringLiteral("404 Implémenter le prédicat."));
    const auto& item = result.artifacts.checklist[1].items[0];
    QCOMPARE(item.source.path, snapshot.first().path);
    QCOMPARE(item.checkbox.length, 1);
    QCOMPARE(reordered.at(item.checkbox.offset), 'x');
    QCOMPARE(item.source.offset, reordered.indexOf("- [x]"));
    QCOMPARE(item.source.line, reordered.first(item.source.offset).count('\n') + 1);
    QVERIFY(reordered.sliced(item.source.offset, item.source.length).endsWith("\r"));
    QCOMPARE(snapshot.first().bytes, reordered);
}

void TeamSddArtifactsTest::refusesUnsafeSnapshots_data() {
    QTest::addColumn<QString>("path");
    QTest::addColumn<int>("kind");
    QTest::addColumn<bool>("replace");
    QTest::newRow("traversal") << root + QStringLiteral("../tasks.md") << 0 << false;
    QTest::newRow("absolute") << QStringLiteral("/") + root + QStringLiteral("tasks.md") << 0
                              << false;
    QTest::newRow("windows-separator") << root + QStringLiteral("sub\\tasks.md") << 0 << false;
    QTest::newRow("trailing-newline") << root + QStringLiteral("tasks.md\n") << 0 << false;
    QTest::newRow("duplicate") << root + QStringLiteral("tasks.md") << 0 << false;
    QTest::newRow("case-alias") << root + QStringLiteral("Tasks.md") << 0 << true;
    QTest::newRow("link") << root + QStringLiteral("tasks.md") << 1 << true;
    QTest::newRow("non-regular") << root + QStringLiteral("tasks.md") << 2 << true;
    QTest::newRow("linked-ancestor") << root.chopped(1) << 1 << false;
    QTest::newRow("baseline-link") << baseline << 1 << false;
}

void TeamSddArtifactsTest::refusesUnsafeSnapshots() {
    QFETCH(QString, path);
    QFETCH(int, kind);
    QFETCH(bool, replace);
    auto snapshot = example;
    if (replace)
        snapshot.removeLast();
    snapshot.append({path, example.last().bytes, static_cast<EntryKind>(kind)});
    const auto result = validateArtifacts(snapshot, change, lanes);
    QVERIFY(result.deliverables.isEmpty());
    QVERIFY(atPath(result, path) || atPath(result, root + QStringLiteral("tasks.md")));
}

void TeamSddArtifactsTest::boundsSnapshot() {
    const QList<QByteArray> suffixes{QByteArray(1, '\xff'),      QByteArray("\xe2\x82", 2),
                                     QByteArray(1, '\0'),        QByteArray("\rtext"),
                                     QByteArray(4097, 'a'),      QByteArray(4097, '\n'),
                                     QByteArray(128 * 1024, 'a')};
    for (const auto& suffix : suffixes) {
        auto snapshot = example;
        snapshot[0].bytes.append(suffix);
        const auto result = validateArtifacts(snapshot, change, lanes);
        QVERIFY(result.deliverables.isEmpty());
        QVERIFY(atPath(result, snapshot[0].path));
    }
    auto snapshot = example;
    snapshot.last().bytes = snapshot.last().bytes.repeated(2000);
    QVERIFY(validateArtifacts(snapshot, change, lanes).deliverables.isEmpty());

    snapshot = example;
    snapshot.append(QList<Entry>(253, {QStringLiteral("extra.md"), {}}));
    QVERIFY(validateArtifacts(snapshot, change, lanes).deliverables.isEmpty());
    QVERIFY(
        validateArtifacts(example, QStringLiteral("../task-filter"), lanes).deliverables.isEmpty());

    snapshot = example;
    const auto accept = snapshot.last().bytes.indexOf("  - Accept:");
    QVERIFY(accept > 0);
    const QByteArray extraCriterion("  - Accept: An extra check.\n");
    snapshot.last().bytes.insert(accept, extraCriterion.repeated(18));
    const auto atCriterionLimit = validateArtifacts(snapshot, change, lanes);
    QCOMPARE(atCriterionLimit.deliverables.size(), 2);
    snapshot.last().bytes.insert(accept, extraCriterion);
    const auto result = validateArtifacts(snapshot, change, lanes);
    QVERIFY(result.deliverables.isEmpty());
    QVERIFY(atPath(result, snapshot.last().path));

    snapshot = example;
    QByteArray items;
    for (int index = 1; index <= 10; ++index) {
        items += "- [ ] Extra. <!-- sdd item extra-" + QByteArray::number(index) +
                 " covers=filter/mixed -->\n  - Accept: Passes.\n";
    }
    snapshot.last().bytes.insert(snapshot.last().bytes.indexOf("- [ ] 1.2"), items);
    const auto atStepLimit = validateArtifacts(snapshot, change, lanes);
    QCOMPARE(atStepLimit.deliverables.size(), 2);
    QCOMPARE(atStepLimit.deliverables.first().steps.size(), 12);
    snapshot.last().bytes.insert(snapshot.last().bytes.indexOf("- [ ] 1.2"),
                                 "- [ ] Overflow. <!-- sdd item overflow covers=filter/mixed -->\n"
                                 "  - Accept: Passes.\n");
    const auto tooManySteps = validateArtifacts(snapshot, change, lanes);
    QVERIFY(tooManySteps.deliverables.isEmpty());
    QVERIFY(atPath(tooManySteps, snapshot.last().path));
}

QTEST_GUILESS_MAIN(TeamSddArtifactsTest)
#include "TeamSddArtifactsTest.moc"
