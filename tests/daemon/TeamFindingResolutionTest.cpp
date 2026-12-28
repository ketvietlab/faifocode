#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"

#include <QFile>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>
#include <memory>

using namespace faifocode::daemon;
using namespace faifocode::daemon::teams;
using namespace team_test;

class TeamFindingResolutionTest final : public QObject {
    Q_OBJECT
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};
    QString id_;
    const QString baseline_{40, QLatin1Char('a')};
    const QString fix_{40, QLatin1Char('c')};
    const QString receiptId_{64, QLatin1Char('b')};
    const Task& task() const { return *teams_->team(team_)->task(id_); }
    QString encoded(const QJsonObject& j) const {
        return QString::fromUtf8(QJsonDocument(j).toJson(QJsonDocument::Compact));
    }
    QString findings(const QString& severity = "p2", const QString& impact = "behavior") const {
        return "```faifocode-findings-v1\n" +
               encoded({{"version", 1},
                        {"findings", QJsonArray{QJsonObject{{"id", "f1"},
                                                            {"severity", severity},
                                                            {"impact", impact},
                                                            {"scope", "task"},
                                                            {"evidence", QString(64, 'e')},
                                                            {"close_when", "prose_line_width_80"},
                                                            {"mandatory_rule", false}}}}}) +
               "\n```\nVerdict: findings";
    }
    QJsonObject request(const QString& action = "resolve_findings") const {
        QJsonObject j{{"version", 1},
                      {"action", action},
                      {"expected_team_revision", teams_->team(team_)->revision},
                      {"expected_task_revision", task().changedRevision},
                      {"head_commit", fix_}};
        if (action == "resolve_findings") {
            j["evidence_id"] = receiptId_;
            j["confidence"] = 99;
            j["resolutions"] = QJsonArray{
                QJsonObject{{"id", "f1"}, {"status", "fixed"}, {"reason", "bounded_fix_verified"}}};
        }
        return j;
    }
    void receipt() {
        risk::VerifiedEvidence e;
        e.teamId = team_;
        e.taskId = id_;
        e.taskRevision = task().changedRevision;
        e.id = receiptId_;
        e.revision = fix_;
        e.reviewedRevision = baseline_;
        e.localFixVerified = true;
        for (const QString& domain : risk::mandatoryDomains())
            e.domains[domain] = risk::Signal::Clear;
        e.requiredChecks = {"required_matrix"};
        e.checks = {{"required_matrix", fix_, QString(64, 'f'), true}};
        e.scopeEvidence = QString(64, 'd');
        e.rollbackEvidence = QString(64, 'e');
        e.materialRiskKnown = e.lowRiskVerified = e.userApprovalsSatisfied = true;
        e.unresolvedFindings = e.unresolvedP0 = e.unresolvedP1 = e.unresolvedFailures = 0;
        host_.routingReceipts.insert(receiptId_, e);
    }
    QString decide(const QJsonObject& j, const QString& actor = "lead") {
        return teams_->acceptReview(team_, id_, encoded(j), "bounded_fix_verified", actor)
            .error.value_or(TeamError{})
            .code;
    }
    QString twoFindings(const QString& severity, const QString& impact) const {
        QJsonArray rows;
        for (const QString& id : {QStringLiteral("f1"), QStringLiteral("f2")})
            rows.append(QJsonObject{{"id", id},
                                    {"severity", severity},
                                    {"impact", impact},
                                    {"scope", "task"},
                                    {"evidence", QString(64, 'e')},
                                    {"close_when", "reuse_or_handover"},
                                    {"mandatory_rule", false}});
        return "```faifocode-findings-v1\n" + encoded({{"version", 1}, {"findings", rows}}) +
               "\n```\nVerdict: findings";
    }
    QJsonObject accept(const QJsonArray& resolutions) const {
        QJsonObject j = request("accept_findings");
        j["resolutions"] = resolutions;
        return j;
    }
  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void init() {
        teams_.reset();
        journal_.reset();
        QFile::remove(directory_.filePath("journal.sqlite3"));
        host_ = {};
        for (const QString& id : {"lead", "dev1", "dev2"})
            host_.add(id);
        host_.add("rev", "claude");
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->load();
        teams_->setQuietPeriod(3600000);
        team_ = teams_->create(standardTeam(), "user").teamId;
        // These cases are about the review passes; the developer's own p2 fixes have theirs.
        QVERIFY(teams_->update(team_, {{"developer_fixes_minor", false}}, "user").ok());
        QVERIFY(teams_
                    ->createTask(team_, {.title = "Prose", .lane = "Web", .criteria = {"Verified"}},
                                 "lead", &id_)
                    .ok());
        QVERIFY(teams_->assignTask(team_, id_, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id_, state::inProgress, "dev1").ok());
        host_.heads[task().branch] = baseline_;
        QVERIFY(teams_
                    ->updateTask(team_, id_,
                                 {{"met", QJsonArray{QJsonObject{{"index", 0}, {"met", true}}}}},
                                 "dev1")
                    .ok());
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", findings(), false);
        QCOMPARE(task().state, state::inProgress);
        QVERIFY(task().reviewFindings && !task().reviewFindings->legacy);
        host_.heads[task().branch] = fix_;
        receipt();
    }
    void leaderVerificationIsFencedAndDoesNotForgeAReviewerVerdict() {
        const auto j = request();
        QCOMPARE(decide(j, "dev1"), "role_forbidden");
        QCOMPARE(decide(j, "rev"), "role_forbidden");
        QVERIFY(decide(j).isEmpty());
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().headCommit, fix_);
        QCOMPARE(task().reviewFindings->revision, baseline_);
        QVERIFY(!review_policy::blocks(*task().reviewFindings));
        int resolved = 0;
        for (const auto& h : task().history) {
            QVERIFY(h.kind != "review_accepted");
            resolved += h.kind == "findings_resolved";
        }
        QCOMPARE(resolved, 1);
        QVERIFY(!decide(j).isEmpty());
        QVERIFY(task().state != state::done);
    }
    void nonblockingFindingsDoNotForgeANoFindingsVerdict() {
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", findings("nit", "preference"), false);
        QCOMPARE(task().state, state::ready);
        QVERIFY(task().reviewFindings && !review_policy::blocks(*task().reviewFindings));
        QString verdict;
        for (const auto& h : task().history)
            if (h.kind == "verdict")
                verdict = h.data.value("verdict").toString();
        QCOMPARE(verdict, "findings");
    }
    void aContradictoryNoFindingsReplyCannotMakeP0Ready() {
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev",
                     findings("p0").replace("Verdict: findings", "Verdict: no findings"), true);
        QCOMPARE(task().state, state::blocked);
        QVERIFY(task().reviewFindings && review_policy::blocks(*task().reviewFindings));
        receipt();
        QCOMPARE(decide(request()), "review_required");
    }
    void incompleteAcceptanceOrCallerRevisionCannotResolve() {
        QVERIFY(teams_
                    ->updateTask(team_, id_,
                                 {{"met", QJsonArray{QJsonObject{{"index", 0}, {"met", false}}}}},
                                 "dev1")
                    .ok());
        receipt();
        QCOMPARE(decide(request()), "acceptance_incomplete");
        auto stale = request();
        stale["expected_task_revision"] = task().changedRevision - 1;
        QCOMPARE(decide(stale), "stale_revision");
        stale = request();
        stale["expected_team_revision"] = teams_->team(team_)->revision - 1;
        QCOMPARE(decide(stale), "stale_revision");
    }
    void missingFailedHighRiskOrStaleEvidenceCannotResolve() {
        host_.routingReceipts.clear();
        QCOMPARE(decide(request()), "evidence_missing");
        receipt();
        host_.routingReceipts[receiptId_].checks[0].passed = false;
        QCOMPARE(decide(request()), "review_required");
        receipt();
        host_.routingReceipts[receiptId_].domains["authentication"] = risk::Signal::RequiresReview;
        QCOMPARE(decide(request()), "review_required");
        receipt();
        host_.routingReceipts[receiptId_].reviewedRevision = fix_;
        QCOMPARE(decide(request()), "review_required");
        receipt();
        host_.heads[task().branch] = baseline_;
        QCOMPARE(decide(request()), "stale_revision");
        QCOMPARE(task().state, state::inProgress);
    }
    // Max review passes is the automatic limit: with four, the third and fourth passes run
    // without the leader, and past them the leader's request needs the user.
    void theTeamsMaxReviewPassesRunWithoutTheLeader() {
        QVERIFY(teams_->update(team_, {{"max_rounds", 4}}, "user").ok());
        for (const int round : {2, 3}) {
            QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
            finishReview(*teams_, "rev", findings("p1"), false);
            QCOMPARE(task().round, round);
            QCOMPARE(task().state, state::inProgress);
        }
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", findings("p1"), false);
        QCOMPARE(task().round, 4);
        QCOMPARE(task().state, state::blocked);
        QCOMPARE(task().reviewBlock, QStringLiteral("round_limit"));
        QCOMPARE(decide(request("request_review")), QStringLiteral("user_decision_required"));
    }

    // Unlimited has no last pass: the leader closes minor findings once the default two passes
    // ran, and never a P1.
    void underUnlimitedTheLeaderClosesMinorFindingsAfterTwoPasses() {
        QVERIFY(teams_->update(team_, {{"max_rounds", unlimitedReviewRounds}}, "user").ok());
        const QJsonArray accepted{
            QJsonObject{{"id", "f1"}, {"status", "accepted"}, {"reason", "owner_scope"}}};
        QCOMPARE(task().round, 1);
        QCOMPARE(decide(accept(accepted)), QStringLiteral("review_required"));
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", findings("p1"), false);
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(decide(accept(accepted)), QStringLiteral("review_required"));
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", findings("p2"), false);
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(decide(accept(accepted)), QString());
        QCOMPARE(task().state, state::ready);
    }

    // A limit raised while a task is blocked at the old one: the leader grants the next pass,
    // once; the same request grants no other.
    void aRaisedLimitLetsTheLeaderGrantOnePassThatCannotReplay() {
        blockAtTheLimit();
        QVERIFY(teams_->update(team_, {{"max_rounds", 4}}, "user").ok());
        const auto j = request("request_review");
        QVERIFY(decide(j).isEmpty());
        QCOMPARE(task().round, 3);
        QCOMPARE(task().state, state::inReview);
        QVERIFY(!decide(j).isEmpty());
        QVERIFY(teams_->team(team_)->decisions.isEmpty());
    }

    // Once the reviewer had the automatic passes, the leader closes p2 findings itself: one
    // handed over to another task, which gets the criterion, one accepted. The task is Ready
    // without another review and without asking the user.
    void theLeaderClosesP2FindingsAfterTheAutomaticPasses() {
        QString other;
        QVERIFY(teams_
                    ->createTask(team_, {.title = "Route", .lane = "Api", .criteria = {"Routed"}},
                                 "lead", &other)
                    .ok());
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", twoFindings("p2", "requirement"), false);
        QCOMPARE(task().state, state::blocked);
        QCOMPARE(task().reviewBlock, QStringLiteral("round_limit"));
        const QJsonArray resolutions{
            QJsonObject{{"id", "f1"},
                        {"status", "handed_over"},
                        {"reason", "route_verifies"},
                        {"task", other},
                        {"criterion", "The route verifies the token."}},
            QJsonObject{{"id", "f2"}, {"status", "accepted"}, {"reason", "owner_scope"}}};
        QCOMPARE(decide(accept(resolutions), "dev1"), QStringLiteral("role_forbidden"));
        QJsonArray itself = resolutions;
        QJsonObject self = itself[0].toObject();
        self["task"] = id_;
        itself[0] = self;
        QCOMPARE(decide(accept(itself)), QStringLiteral("invalid_payload"));
        self["task"] = "T-99";
        itself[0] = self;
        QCOMPARE(decide(accept(itself)), QStringLiteral("invalid_payload"));
        // Closing one of two blocking findings closes nothing.
        QCOMPARE(decide(accept({resolutions[1]})), QStringLiteral("review_required"));
        QCOMPARE(task().state, state::blocked);

        QVERIFY(decide(accept(resolutions)).isEmpty());
        QCOMPARE(task().state, state::ready);
        QVERIFY(task().acceptance);
        QCOMPARE(task().acceptance->source, QStringLiteral("leader_acceptance"));
        QVERIFY(!review_policy::blocks(*task().reviewFindings));
        QCOMPARE(task().reviewFindings->findings.at(0).status, QStringLiteral("handed_over"));
        QCOMPARE(task().reviewFindings->findings.at(0).owner, other);
        QCOMPARE(task().reviewFindings->findings.at(1).status, QStringLiteral("accepted"));
        const Task& target = *teams_->team(team_)->task(other);
        QCOMPARE(target.criteria.size(), 2);
        QCOMPARE(target.criteria.last().text, QStringLiteral("The route verifies the token."));
        QVERIFY(!target.criteria.last().met);
        int accepted = 0;
        for (const auto& entry : task().history) {
            QVERIFY(entry.kind != "review_accepted");
            accepted += entry.kind == "findings_accepted";
        }
        QCOMPARE(accepted, 1);
        QVERIFY(teams_->team(team_)->decisions.isEmpty());
        // A replay finds nothing open.
        QVERIFY(!decide(accept(resolutions)).isEmpty());
    }
    // Before the automatic passes, and for p0/p1, the reviewer decides.
    void theLeaderCannotCloseFindingsEarlyOrAboveP2() {
        const QJsonArray accepted{
            QJsonObject{{"id", "f1"}, {"status", "accepted"}, {"reason", "owner_scope"}}};
        QCOMPARE(task().round, 1);
        QCOMPARE(decide(accept(accepted)), QStringLiteral("review_required"));
        blockAtTheLimit();
        QCOMPARE(decide(accept(accepted)), QStringLiteral("review_required"));
        QCOMPARE(task().state, state::blocked);
    }

    // The user owns the team: any severity, at any pass, with a note; the acceptance names the
    // user and survives a reload of the journal.
    void theUserClosesFindingsOfAnySeverity() {
        using Closure = TeamCoordinator::FindingClosure;
        const auto close = [&](const QList<Closure>& closures, const QString& note,
                               const QString& actor = "user") {
            return teams_->closeFindings(team_, id_, closures, note, actor)
                .error.value_or(TeamError{})
                .code;
        };
        blockAtTheLimit();
        const QList<Closure> accepted{{.id = "f1", .status = "accepted"}};
        QCOMPARE(close(accepted, "Good enough", "lead"), QStringLiteral("role_forbidden"));
        QCOMPARE(close(accepted, "  "), QStringLiteral("invalid_payload"));
        QCOMPARE(close({{.id = "f1", .status = "fixed"}}, "Done"),
                 QStringLiteral("invalid_payload"));
        QCOMPARE(
            close({{.id = "f1", .status = "handed_over", .task = id_, .criterion = "x"}}, "Later"),
            QStringLiteral("invalid_payload"));
        QCOMPARE(close({{.id = "f9", .status = "accepted"}}, "Done"),
                 QStringLiteral("review_required"));
        QCOMPARE(task().state, state::blocked);

        QVERIFY(close(accepted, "The p1 is a false alarm.").isEmpty());
        QCOMPARE(task().state, state::ready);
        QVERIFY(task().acceptance);
        QCOMPARE(task().acceptance->source, QStringLiteral("owner_acceptance"));
        QCOMPARE(task().acceptance->actor, QStringLiteral("user"));
        QVERIFY(completion::valid(*teams_->team(team_), task()));
        const auto& finding = task().reviewFindings->findings.at(0);
        QCOMPARE(finding.severity, QStringLiteral("p1"));
        QCOMPARE(finding.status, QStringLiteral("accepted"));
        QCOMPARE(finding.actor, QStringLiteral("user"));
        QCOMPARE(finding.resolvedRevision, fix_);
        QVERIFY(!review_policy::blocks(*task().reviewFindings));
        QVERIFY(std::any_of(task().history.cbegin(), task().history.cend(),
                            [](const auto& e) { return e.kind == "findings_accepted"; }));
        // A replay finds nothing open.
        QCOMPARE(close(accepted, "Again"), QStringLiteral("invalid_transition"));

        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->load();
        QVERIFY(task().reviewFindings && !task().reviewFindings->legacy);
        QCOMPARE(task().reviewFindings->findings.at(0).status, QStringLiteral("accepted"));
        QVERIFY(completion::valid(*teams_->team(team_), task()));
    }
    // At the first pass, a finding handed over gives the other task a criterion for it; a
    // dirty checkout or an unmet criterion closes nothing.
    void theUserHandsAFindingOverAtTheFirstPass() {
        QString other;
        QVERIFY(teams_
                    ->createTask(team_, {.title = "Route", .lane = "Api", .criteria = {"Routed"}},
                                 "lead", &other)
                    .ok());
        const QList<TeamCoordinator::FindingClosure> handed{
            {.id = "f1", .status = "handed_over", .task = other, .criterion = "Lines fit."}};
        QCOMPARE(task().round, 1);
        host_.dirty.insert(task().worktree);
        QCOMPARE(teams_->closeFindings(team_, id_, handed, "Later", "user").error->code,
                 QStringLiteral("stale_revision"));
        host_.dirty.remove(task().worktree);
        QVERIFY(teams_
                    ->updateTask(team_, id_,
                                 {{"met", QJsonArray{QJsonObject{{"index", 0}, {"met", false}}}}},
                                 "user")
                    .ok());
        QCOMPARE(teams_->closeFindings(team_, id_, handed, "Later", "user").error->code,
                 QStringLiteral("acceptance_incomplete"));
        QVERIFY(teams_
                    ->updateTask(team_, id_,
                                 {{"met", QJsonArray{QJsonObject{{"index", 0}, {"met", true}}}}},
                                 "user")
                    .ok());
        QVERIFY(teams_->closeFindings(team_, id_, handed, "Later", "user").ok());
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().reviewFindings->findings.at(0).owner, other);
        QCOMPARE(teams_->team(team_)->task(other)->criteria.last().text,
                 QStringLiteral("Lines fit."));
    }

  private:
    // The task of init() at the team's limit of two passes, blocked by a p1 finding.
    void blockAtTheLimit() {
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        finishReview(*teams_, "rev", findings("p1"), false);
        QCOMPARE(task().state, state::blocked);
        QCOMPARE(task().reviewBlock, QStringLiteral("round_limit"));
        QCOMPARE(task().round, 2);
    }
    [[nodiscard]] QList<Decision> passDecisions() const {
        QList<Decision> result;
        for (const Decision& decision : teams_->team(team_)->decisions)
            if (decision.kind == decision_kind::reviewPass)
                result.append(decision);
        return result;
    }

  private slots:
    // Max review passes is the owner's limit: past it the leader's request does not start a
    // pass. The user is asked once, and the first choice sends the task to review.
    void aPassBeyondTheTeamsLimitIsTheUsersToAllow() {
        blockAtTheLimit();
        QCOMPARE(decide(request("request_review")), QStringLiteral("user_decision_required"));
        QCOMPARE(task().state, state::blocked);
        QCOMPARE(task().round, 2);
        QCOMPARE(passDecisions().size(), 1);
        const Decision asked = passDecisions().first();
        QCOMPARE(asked.state, QStringLiteral("open"));
        QCOMPARE(asked.taskId, id_);
        QCOMPARE(asked.choices.size(), 2);
        QVERIFY(asked.question.contains(id_));
        // Asking again raises nothing new, and nobody else can ask at all.
        QCOMPARE(decide(request("request_review")), QStringLiteral("user_decision_required"));
        QCOMPARE(decide(request("request_review"), "dev1"), QStringLiteral("role_forbidden"));
        QCOMPARE(passDecisions().size(), 1);
        // The developer cannot walk around the limit while the user decides.
        QVERIFY(!teams_->moveTask(team_, id_, state::inReview, "dev1").ok());

        host_.messages.clear();
        QVERIFY(teams_->answerDecision(team_, asked.id, asked.choices.first(), "user").ok());
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(task().round, 3);
        QCOMPARE(task().headCommit, fix_);
        int granted = 0;
        for (const auto& entry : task().history)
            granted +=
                entry.kind == "review_arbitrated" && entry.data.value("actor").toString() == "user"
                    ? 1
                    : 0;
        QCOMPARE(granted, 1);
        // The owner is not woken for an answer that sends its task to the reviewer.
        for (const TeamMessage& message : host_.of("decision"))
            QCOMPARE(message.toSession, QStringLiteral("lead"));
        // The allowed pass is one pass: findings that block ask the user again.
        finishReview(*teams_, "rev", findings("p1"), false);
        QCOMPARE(task().state, state::blocked);
        QCOMPARE(decide(request("request_review")), QStringLiteral("user_decision_required"));
        QCOMPARE(passDecisions().size(), 2);
    }

    void aDeclinedPassLeavesTheTaskBlockedForTheLeader() {
        blockAtTheLimit();
        QCOMPARE(decide(request("request_review")), QStringLiteral("user_decision_required"));
        const Decision asked = passDecisions().first();
        host_.messages.clear();
        QVERIFY(teams_->answerDecision(team_, asked.id, asked.choices.last(), "user").ok());
        QCOMPARE(task().state, state::blocked);
        QCOMPARE(task().reviewBlock, QStringLiteral("round_limit"));
        QCOMPARE(task().round, 2);
        QVERIFY2(task().question.contains(asked.id), qPrintable(task().question));
        QCOMPARE(host_.of("decision").size(), 1);
        QCOMPARE(host_.of("decision").first().toSession, QStringLiteral("lead"));
        QVERIFY(!host_.of("decision").first().body.contains("can go on"));
        // A written answer is no permission either.
        QCOMPARE(decide(request("request_review")), QStringLiteral("user_decision_required"));
        QVERIFY(teams_->answerDecision(team_, passDecisions().last().id, "Ship it as it is", "user")
                    .ok());
        QCOMPARE(task().state, state::blocked);
    }

    // The last pass the owner allows keeps minor findings on the task instead of sending it
    // around again; what breaks a requirement, a check or a rule, or is p0/p1, still blocks.
    void theLastAllowedPassKeepsMinorFindingsOnTheTask() {
        QFETCH(QString, severity);
        QFETCH(QString, impact);
        QFETCH(bool, ready);
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        QVERIFY(host_.of("review").last().body.contains("last review pass"));
        finishReview(*teams_, "rev", findings(severity, impact), false);
        QCOMPARE(task().round, 2);
        QCOMPARE(task().state, ready ? state::ready : state::blocked);
        QVERIFY(task().reviewFindings);
        QCOMPARE(review_policy::blocks(*task().reviewFindings), !ready);
        QCOMPARE(task().reviewFindings->findings.first().status,
                 ready ? QStringLiteral("accepted_at_limit") : QStringLiteral("open"));
        // Stored and read back as it is.
        const auto stored = review_policy::fromJson(review_policy::toJson(*task().reviewFindings));
        QVERIFY(stored);
        QCOMPARE(review_policy::blocks(*stored), !ready);
        bool told = false;
        for (const auto& update : journal_->teamUpdates(team_, false, 100))
            told = told || (update.kind == (ready ? "verdict" : "round_limit") &&
                            update.text.contains(ready ? "None of them blocks" : "you decide"));
        QVERIFY(told);
    }
    void theLastAllowedPassKeepsMinorFindingsOnTheTask_data() {
        QTest::addColumn<QString>("severity");
        QTest::addColumn<QString>("impact");
        QTest::addColumn<bool>("ready");
        QTest::newRow("p2 behavior") << "p2" << "behavior" << true;
        QTest::newRow("nit behavior") << "nit" << "behavior" << true;
        QTest::newRow("p1") << "p1" << "behavior" << false;
        QTest::newRow("p0") << "p0" << "behavior" << false;
        QTest::newRow("unknown severity") << "unknown" << "behavior" << false;
        QTest::newRow("p2 requirement") << "p2" << "requirement" << false;
        QTest::newRow("p2 required check") << "p2" << "required_check" << false;
        QTest::newRow("p2 unknown impact") << "p2" << "unknown" << false;
    }

    // developer_fixes_minor: the developer fixes p2 findings on a new commit and the task is
    // Ready without another pass; the reviewer's findings stay, marked fixed by the developer.
    void aDeveloperFixesP2FindingsWithoutAnotherPass() {
        QVERIFY(teams_->update(team_, {{"developer_fixes_minor", true}}, "user").ok());
        const auto reviews = host_.of("review").size();
        // Only with the record of its checks on that commit.
        const auto refused = teams_->moveTask(team_, id_, state::inReview, "dev1");
        QVERIFY(refused.error);
        QCOMPARE(refused.error->code, QStringLiteral("verification_missing"));
        QVERIFY(teams_
                    ->updateTask(team_, id_,
                                 {{"note", "Tests on " + fix_.left(9) + ": 12 passed."}}, "dev1")
                    .ok());
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        QCOMPARE(task().state, state::ready);
        QCOMPARE(host_.of("review").size(), reviews);
        QCOMPARE(task().round, 1);
        QCOMPARE(task().reviewFindings->findings.first().status,
                 QStringLiteral("fixed_by_developer"));
        QCOMPARE(task().reviewFindings->findings.first().resolvedRevision, fix_);
        QCOMPARE(task().acceptance->source, QStringLiteral("developer_verified_fix"));
        QVERIFY(completion::valid(*teams_->team(team_), task()));
        const auto said = std::find_if(task().history.cbegin(), task().history.cend(),
                                       [](const auto& e) { return e.kind == "findings_resolved"; });
        QVERIFY(said != task().history.cend());
        QCOMPARE(said->data.value("route").toString(), QStringLiteral("developer_verified_fix"));
        // Stored and read back as it is.
        QVERIFY(review_policy::fromJson(review_policy::toJson(*task().reviewFindings)));
        // Turning the setting off takes the acceptance back to the reviewer.
        QVERIFY(teams_->update(team_, {{"developer_fixes_minor", false}}, "user").ok());
        QVERIFY(!completion::valid(*teams_->team(team_), task()));
    }
    // Handed back on the reviewed commit, nothing was fixed: the reviewer looks again.
    void anUnchangedCommitStillGoesToTheReviewer() {
        QVERIFY(teams_->update(team_, {{"developer_fixes_minor", true}}, "user").ok());
        host_.heads[task().branch] = baseline_;
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(task().reviewFindings->findings.first().status, QStringLiteral("open"));
    }
    // Only a review whose every finding is p2 or nit with a known, non-mandatory impact.
    void onlyMinorFindingsAreTheDevelopersToClose() {
        QFETCH(QString, severity);
        QFETCH(QString, impact);
        QFETCH(bool, closed);
        const auto record =
            review_policy::reply(findings(severity, impact), baseline_, "rev", 1, true);
        QVERIFY(record);
        QCOMPARE(review_policy::developerFixes(*record, fix_, "dev1", "2026-12-21T00:00:00.000Z")
                     .has_value(),
                 closed);
        QVERIFY(
            !review_policy::developerFixes(*record, baseline_, "dev1", "2026-12-21T00:00:00.000Z"));
    }
    void onlyMinorFindingsAreTheDevelopersToClose_data() {
        QTest::addColumn<QString>("severity");
        QTest::addColumn<QString>("impact");
        QTest::addColumn<bool>("closed");
        QTest::newRow("p2 behavior") << "p2" << "behavior" << true;
        QTest::newRow("nit behavior") << "nit" << "behavior" << true;
        QTest::newRow("p1") << "p1" << "behavior" << false;
        QTest::newRow("p0") << "p0" << "behavior" << false;
        QTest::newRow("unknown severity") << "unknown" << "behavior" << false;
        QTest::newRow("p2 unknown impact") << "p2" << "unknown" << false;
    }

    // Before the last pass the same finding goes back to its developer, as it always did.
    void anEarlierPassStillSendsMinorFindingsBack() {
        QCOMPARE(task().round, 1);
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(task().reviewFindings->findings.first().status, QStringLiteral("open"));
        QVERIFY(!host_.of("review").first().body.contains("last review pass"));
    }

    // With one pass, the first review is the last: a minor finding does not start a second.
    void aTeamWithOnePassIsReadyAfterItWhenOnlyMinorFindingsRemain() {
        QVERIFY(teams_->update(team_, {{"max_rounds", 1}}, "user").ok());
        QString other;
        secondTaskInReview(&other);
        QVERIFY(!other.isEmpty());
        QVERIFY(host_.of("review").last().body.contains("last review pass"));
        finishReview(*teams_, "rev", findings(), false);
        QCOMPARE(teams_->team(team_)->task(other)->round, 1);
        QCOMPARE(teams_->team(team_)->task(other)->state, state::ready);
    }

    // The reviewer graded against the limit its pass started with: lowering the setting while
    // it reads does not turn its findings into ones kept on the task.
    void aLimitLoweredDuringAPassDoesNotAcceptItsFindings() {
        QString other;
        secondTaskInReview(&other);
        QVERIFY(!other.isEmpty());
        QVERIFY(!host_.of("review").last().body.contains("last review pass"));
        QVERIFY(teams_->update(team_, {{"max_rounds", 1}}, "user").ok());
        finishReview(*teams_, "rev", findings(), false);
        const Task* quick = teams_->team(team_)->task(other);
        QCOMPARE(quick->state, state::inProgress);
        QCOMPARE(quick->reviewFindings->findings.first().status, QStringLiteral("open"));
    }

    // And raising it does not take back what the reviewer was told about its last pass.
    void aLimitRaisedDuringTheLastPassStillKeepsMinorFindings() {
        QVERIFY(teams_->update(team_, {{"max_rounds", 1}}, "user").ok());
        QString other;
        secondTaskInReview(&other);
        QVERIFY(!other.isEmpty());
        QVERIFY(teams_->update(team_, {{"max_rounds", 3}}, "user").ok());
        finishReview(*teams_, "rev", findings(), false);
        QCOMPARE(teams_->team(team_)->task(other)->state, state::ready);
    }

    // The user's answer belongs to the block it was asked at. A task that left it and is
    // blocked again, with other work, needs a new question.
    void anApprovalAskedAtAnEarlierBlockGrantsNothing() {
        blockAtTheLimit();
        QCOMPARE(decide(request("request_review")), QStringLiteral("user_decision_required"));
        const Decision asked = passDecisions().first();
        const TeamResult back = teams_->moveTask(team_, id_, state::inProgress, "dev1");
        QVERIFY2(back.ok(), qPrintable(back.error ? back.error->message : QString()));
        QCOMPARE(passDecisions().first().state, QStringLiteral("withdrawn"));
        (void)teams_->moveTask(team_, id_, state::inReview, "dev1");
        QCOMPARE(task().state, state::blocked);
        QCOMPARE(task().reviewBlock, QStringLiteral("round_limit"));
        QCOMPARE(task().round, 2);
        const TeamResult late =
            teams_->answerDecision(team_, asked.id, asked.choices.first(), "user");
        QCOMPARE(late.error.value_or(TeamError{}).code, QStringLiteral("decision_closed"));
        QCOMPARE(task().state, state::blocked);
        QCOMPARE(task().round, 2);
        QCOMPARE(decide(request("request_review")), QStringLiteral("user_decision_required"));
        QCOMPARE(passDecisions().size(), 2);
        QCOMPARE(passDecisions().last().state, QStringLiteral("open"));
    }

  private:
    // A second task of the team, handed to its first review; `id` stays empty when it fails.
    void secondTaskInReview(QString* id) {
        QString other;
        QVERIFY(teams_
                    ->createTask(team_, {.title = "Quick", .lane = "Web", .criteria = {"Works"}},
                                 "lead", &other)
                    .ok());
        QVERIFY(teams_->assignTask(team_, other, "dev2", "lead").ok());
        QVERIFY(teams_->moveTask(team_, other, state::inProgress, "dev2").ok());
        host_.heads[teams_->team(team_)->task(other)->branch] = QString(40, QLatin1Char('d'));
        QVERIFY(teams_
                    ->updateTask(team_, other,
                                 {{"met", QJsonArray{QJsonObject{{"index", 0}, {"met", true}}}}},
                                 "dev2")
                    .ok());
        const TeamResult moved = teams_->moveTask(team_, other, state::inReview, "dev2");
        QVERIFY2(moved.ok(), qPrintable(moved.error ? moved.error->message : QString()));
        *id = other;
    }
};
QTEST_GUILESS_MAIN(TeamFindingResolutionTest)
#include "TeamFindingResolutionTest.moc"
