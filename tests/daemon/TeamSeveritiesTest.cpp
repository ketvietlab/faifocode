// ADR 0132: a verdict without a readable faifocode-findings-v1 block is asked for its
// severities once, in the same round, so minor findings can take the developer's own path
// (developer_fixes_minor). A fake runtime; the last case runs the real broker with stand-in
// providers. No provider quota.
#include "AgentTestFixture.h"
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/TeamCompletionPolicy.h"
#include "teams/TeamCoordinator.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <memory>

using namespace faifocode::daemon;
using namespace faifocode::daemon::teams;
using namespace team_test;

namespace {

const QString pullRequest = QStringLiteral("https://example.invalid/shop/pull/7");
const QString prose =
    QStringLiteral("- L1 (Low), web/cart.ts:4: the total is stale.\nVerdict: findings");

QJsonObject finding(const QString& severity = QStringLiteral("p2"),
                    const QString& impact = QStringLiteral("behavior"),
                    const bool mandatory = false) {
    return {{"id", "l1"},
            {"severity", severity},
            {"impact", impact},
            {"scope", "task"},
            {"close_when", "regression_passes"},
            {"mandatory_rule", mandatory}};
}

QString block(const QJsonArray& findings) {
    return "```faifocode-findings-v1\n" +
           QString::fromUtf8(QJsonDocument(QJsonObject{{"version", 1}, {"findings", findings}})
                                 .toJson(QJsonDocument::Compact)) +
           "\n```";
}

QJsonObject second() {
    QJsonObject other = finding();
    other["id"] = "l2";
    return other;
}

} // namespace

class TeamSeveritiesTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    FakeHost host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};
    QString id_;
    const QString reviewed_{40, QLatin1Char('a')};
    const QString fix_{40, QLatin1Char('c')};

    const Team& team() const { return *teams_->team(team_); }
    const Task& task() const { return *team().task(id_); }
    // The review in flight, as the reviewer's turn answers it.
    QString request() const { return firstReviews(team()).message; }
    void answer(const QString& text, const QString& failure = {}) {
        teams_->reviewFinished("rev", request(), text, text.contains("Verdict: no findings"),
                               failure);
    }
    // The review messages to `session`: the reviewer's requests, or the findings a developer
    // gets back.
    QList<TeamMessage> sentTo(const QString& session) const {
        QList<TeamMessage> result;
        for (const TeamMessage& message : host_.of("review"))
            if (message.toSession == session)
                result.append(message);
        return result;
    }
    qsizetype asked() const { return sentTo("rev").size(); }
    bool met(const bool value) {
        return teams_
            ->updateTask(team_, id_,
                         {{"met", QJsonArray{QJsonObject{{"index", 0}, {"met", value}}}}}, "dev1")
            .ok();
    }
    // The developer commits `head`, records its checks on it and hands the task back.
    TeamResult handBack(const QString& head) {
        return handBack(head, QStringLiteral("Cart tests on %1: 12 passed.").arg(head.left(9)));
    }
    TeamResult handBack(const QString& head, const QString& record) {
        host_.heads[task().branch] = head;
        if (!record.isEmpty() && !note(record))
            return {.error = TeamError{"note_refused", record}};
        return teams_->moveTask(team_, id_, state::inReview, "dev1");
    }
    bool note(const QString& text, const QString& actor = QStringLiteral("dev1")) {
        return teams_->updateTask(team_, id_, {{"note", text}}, actor).ok();
    }
    // Finishes the review in flight and hands a new task to review, with the settings the team
    // has now.
    void startOver(const QString& url = {}) {
        answer("Fine.\nVerdict: no findings");
        QVERIFY(teams_
                    ->createTask(team_, {.title = "Total", .lane = "Web", .criteria = {"Adds"}},
                                 "lead", &id_)
                    .ok());
        QVERIFY(teams_->assignTask(team_, id_, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id_, state::inProgress, "dev1").ok());
        if (!url.isEmpty())
            QVERIFY(teams_->updateTask(team_, id_, {{"pull_request", url}}, "lead").ok());
        QVERIFY(met(true));
        // Each commit belongs to one task.
        QVERIFY(handBack(QString(40, QLatin1Char('b'))).ok());
        QCOMPARE(task().state, state::inReview);
    }
    int updates(const QString& kind, const QString& text = {}) const {
        int found = 0;
        for (const auto& update : journal_->teamUpdates(team_, false, 200))
            found += update.kind == kind && update.text.contains(text);
        return found;
    }
    const HistoryEntry* last(const QString& kind) const {
        const auto& history = task().history;
        const auto it = std::find_if(history.crbegin(), history.crend(),
                                     [&](const HistoryEntry& entry) { return entry.kind == kind; });
        return it == history.crend() ? nullptr : &*it;
    }
    void reload() {
        teams_.reset();
        journal_.reset();
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), &host_);
        teams_->setQuietPeriod(3600000);
        teams_->load();
    }
    bool store(const QString& state) {
        return journal_->insertAgentMessage(
            {.id = request(),
             .chainId = request(),
             .toSession = "rev",
             .toGeneration = 1,
             .kind = "review",
             .expectReply = true,
             .state = state,
             .delivery = state == "delivered" ? QStringLiteral("auto") : QString{},
             .deliveredTurn = state == "delivered" ? 10 : 0,
             .createdAt = nowIso()});
    }
    // The kept verdict was recorded without severities: it blocks, in its round, and the team
    // is told why. Nobody is asked again.
    void verifyRecordedWithoutSeverities(const int round = 1) {
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(task().round, round);
        QVERIFY(request().isEmpty());
        QVERIFY(task().reviewFindings && task().reviewFindings->legacy);
        QCOMPARE(sentTo("dev1").size(), 1);
        QVERIFY(sentTo("dev1").last().body.contains("the total is stale"));
        QVERIFY(!sentTo("dev1").last().body.contains("without another review"));
        QCOMPARE(updates("verdict", "also when asked again, so every finding blocks"), 1);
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
        QVERIFY(team().developerFixesMinor);
        QCOMPARE(team().mergePolicy, QStringLiteral("leader"));
        QVERIFY(teams_
                    ->createTask(team_, {.title = "Cart", .lane = "Web", .criteria = {"Adds one"}},
                                 "lead", &id_)
                    .ok());
        QVERIFY(teams_->assignTask(team_, id_, "dev1", "lead").ok());
        QVERIFY(teams_->moveTask(team_, id_, state::inProgress, "dev1").ok());
        QVERIFY(met(true));
        QVERIFY(handBack(reviewed_).ok());
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(asked(), 1);
    }

    // The whole way of a small finding: a verdict in prose, one question for its severities,
    // the developer's fix on a new commit, Ready and offered to the leader. One review pass.
    void aMinorFindingWithoutABlockIsReadyAfterOnePass() {
        const QString first = request();
        answer(prose);
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(task().round, 1);
        QCOMPARE(asked(), 2);
        const TeamMessage question = sentTo("rev").last();
        QCOMPARE(question.toSession, QStringLiteral("rev"));
        QCOMPARE(question.taskId, id_);
        QCOMPARE(question.id, request());
        QVERIFY(question.id != first);
        QVERIFY(question.expectReply);
        QVERIFY(question.body.contains(reviewed_));
        QVERIFY(question.body.contains("the total is stale"));
        QVERIFY(question.body.contains("Do not review again"));
        // Nothing for the leader or the developer yet, and no pass is counted for the question.
        QCOMPARE(updates("verdict"), 0);
        QVERIFY(sentTo("dev1").isEmpty());

        answer(block({finding()}));
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(task().round, 1);
        QCOMPARE(task().headCommit, reviewed_);
        QVERIFY(task().reviewFindings && !task().reviewFindings->legacy);
        QCOMPARE(task().reviewFindings->reviewer, QStringLiteral("rev"));
        QCOMPARE(sentTo("dev1").size(), 1);
        QCOMPARE(sentTo("dev1").last().toSession, QStringLiteral("dev1"));
        QVERIFY(sentTo("dev1").last().body.contains("the total is stale"));
        QVERIFY(sentTo("dev1").last().body.contains("without another review"));

        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().round, 1);
        QCOMPARE(asked(), 2);
        QVERIFY(completion::valid(team(), task()));
        QVERIFY(task().mergeOffered);
        QCOMPARE(updates("merge_ready"), 1);
    }

    void aMalformedBlockIsAskedForToo() {
        QJsonObject noScope = finding();
        noScope.remove("scope");
        answer(block({noScope}) + "\n" + prose);
        QCOMPARE(asked(), 2);
        answer(block({finding()}));
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().round, 1);
    }

    // No findings needs no block. A broken one may name a finding, so it is asked for, and an
    // empty list answers it.
    void aCleanVerdictWithoutABlockIsNotAsked() {
        answer("Fine.\nVerdict: no findings");
        QCOMPARE(task().state, state::ready);
        QCOMPARE(asked(), 1);
    }
    void aCleanVerdictWithABrokenBlockIsReadyOnceItIsRead() {
        answer("```faifocode-findings-v1\n{oops\n```\nVerdict: no findings");
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(asked(), 2);
        answer(block({}));
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().round, 1);
    }

    void aBlockInTheVerdictIsNotAskedForAgain() {
        answer(block({finding()}) + "\n" + prose);
        QCOMPARE(asked(), 1);
        QCOMPARE(task().state, state::inProgress);
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
    }

    // Asked once. Whatever the answer is worth, the verdict is recorded and the task goes on.
    void anUnusableAnswerBlocksAsBefore() {
        QFETCH(QString, verdict);
        QFETCH(QString, reply);
        QFETCH(QString, failure);
        answer(verdict);
        QCOMPARE(asked(), 2);
        answer(reply, failure);
        verifyRecordedWithoutSeverities();
        QVERIFY(last("verdict")->text.contains("every finding blocks"));
        // The fix then needs the reviewer, as before.
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(asked(), 3);
        QVERIFY(sentTo("rev").last().body.contains("(round 2 of 2)"));
    }
    void anUnusableAnswerBlocksAsBefore_data() {
        QTest::addColumn<QString>("verdict");
        QTest::addColumn<QString>("reply");
        QTest::addColumn<QString>("failure");
        const QString high = "- H1 (High), web/cart.ts:9: loses money.\n" + prose;
        // Padding that pushes what follows it past the kept text.
        const QString filler = QString(400, QLatin1Char('x')) + "\n";
        const QString far = filler.repeated(60);
        QJsonObject noScope = finding("p1");
        noScope.remove("scope");
        QJsonObject strictRule = finding("p2", "behavior", true);
        strictRule.remove("scope");
        QTest::newRow("prose again") << prose << "It is only a low finding, p2." << "";
        QTest::newRow("malformed again") << prose << block({noScope}) << "";
        QTest::newRow("two blocks")
            << prose << block({finding()}) + "\n" + block({finding()}) << "";
        QTest::newRow("empty list") << prose << block({}) << "";
        QTest::newRow("empty reply") << prose << "" << "";
        QTest::newRow("no reply") << prose << "" << "no_reply";
        QTest::newRow("interrupted") << prose << "" << "turn_interrupted";
        QTest::newRow("a high finding made minor") << high << block({finding()}) << "";
        QTest::newRow("a p1 made minor")
            << block({noScope}) + "\n" + prose << block({finding()}) << "";
        QTest::newRow("a mandatory rule dropped")
            << block({strictRule}) + "\n" + prose << block({finding()}) << "";
        // The kept text is cut before the second block: what is left reads as one valid block.
        const QString twoBlocks =
            prose + "\n" + block({finding()}) + "\n" + far + block({finding("p1")});
        QTest::newRow("cut to a valid block, no reply") << twoBlocks << "" << "no_reply";
        QTest::newRow("cut to a valid block, made minor") << twoBlocks << block({finding()}) << "";
        QTest::newRow("a high finding past the cut")
            << prose + "\n" + far + "- H1 (High), web/cart.ts:9: loses money." << block({finding()})
            << "";
        QTest::newRow("a mandatory rule past the cut")
            << prose + "\n" + far + block({strictRule}) << block({finding()}) << "";
        // The ways reviewers write a serious finding.
        const QList<std::pair<const char*, QString>> written{
            {"[P1]", "- [P1] web/cart.ts:9: loses money."},
            {"P0:", "P0: web/cart.ts:9 loses money."},
            {"id and P1", "- **F1 · P1** — `web/cart.ts:9` — loses money."},
            {"high after a file", "web/cart.ts:9 high: loses money.\n- Medium: a slow query."},
            {"high without a mark", "web/cart.ts:9 high loses money.\n- **Medium**, b.ts:1: slow."},
            {"High in a table", "| web/cart.ts:9 | High | loses money |"},
            {"heading", "### Critical\nweb/cart.ts:9 loses money."},
            {"severity field", "severity: high\nweb/cart.ts:9 loses money."},
            {"summary only", "Summary: 1 High, 0 Medium, 1 Low."},
            {"unknown", "- web/cart.ts:9 (severity: unknown): may lose money."},
            {"Vietnamese", "- Mức độ: cao. web/cart.ts:9 mất tiền."},
            {"back again", "- [P1] web/cart.ts:9: fixed in abc1234 but still loses money."},
            {"none and one", "No P0. P1: web/cart.ts:9 loses money."},
            {"none, one", "No P0, P1: web/cart.ts:9 loses money."},
            {"_P1_", "- _P1_ web/cart.ts:9 loses money."},
            {"__P0__", "- __P0__ web/cart.ts:9 loses money."},
            {"___P1___", "___P1___: web/cart.ts:9 loses money."},
            {"~~`P1`~~", "- ~~`P1`~~ web/cart.ts:9 loses money."},
            {"_High_", "- _High_ web/cart.ts:9 loses money."},
            {"__F1__ · __P1__", "- __F1__ · __P1__ — web/cart.ts:9 loses money."},
            {"P1 beside an underscore", "- F1_P1 web/cart.ts:9 loses money."},
            {"P-1", "- P-1: web/cart.ts:9 loses money."},
            {"full width", QStringLiteral("- \uFF301: web/cart.ts:9 loses money.")},
            {"hidden space", QStringLiteral("- P\u200B1: web/cart.ts:9 loses money.")},
            {"on the verdict line", "Verdict: findings (P1: web/cart.ts:9 loses money)"},
            {"id: Unknown", "F1: Unknown — cart.cpp:9"},
            {"id, Unknown", "- **F1**, _unknown_, cart.cpp:9: may lose money."},
            {"id Unknown", "- F1 Unknown cart.cpp:9 may lose money."},
            {"Unknown first", "Unknown cart.cpp:9 may lose money."},
            {"severity unknown", "The severity unknown to me: cart.cpp:9 may lose money."},
            {"unknown severity", "A finding of unknown severity: cart.cpp:9."},
            {"unknown after a minor one", "- F1 (Low), a.ts:1. F2 unknown may lose money."},
            {"id: Cao", "F1: Cao — cart.cpp:9 mất tiền."},
            {"settled and one", "✅ fixed the total; web/cart.ts:9 P1 loses money."},
            {"fixed in part", "- [P1] web/cart.ts:9 loses money (fixed in part)"},
            {"JSON over lines", "{\"severity\":\n        \"p1\"}"},
            {"JSON unknown over lines", "{\"severity\"\n:\n        \"unknown\"}"},
            {"JSON without a level", "{\"severity\": null}"},
            {"JSON of another scale", "{\"severity\": \"major\"}"}};
        for (const auto& [name, line] : written)
            QTest::newRow(name) << line + "\n" + prose << block({finding()}) << "";
        // A mandatory rule, however its JSON is laid out, or in words.
        const QString compact = block({strictRule});
        const QList<std::pair<const char*, QString>> rules{
            {"rule: indented", QString(compact).replace(":true", ":\n        true")},
            {"rule: far away",
             QString(compact).replace(":true", QString(40, ' ') + ":\r\n\t\ttrue")},
            {"rule: quoted", QString(compact).replace(":true", ": \"true\"")},
            {"rule: a number", QString(compact).replace(":true", ": 1")},
            {"rule: no value", QString(compact).replace(":true", "")},
            {"rule: after a false one",
             block({noScope}).replace("\"p1\"", "\"p2\"") + "\n" + compact},
            {"rule: in words", "web/cart.ts:4 breaks a mandatory rule."},
            {"rule: in Vietnamese", "web/cart.ts:4 vi phạm quy tắc bắt buộc."}};
        for (const auto& [name, text] : rules)
            QTest::newRow(name) << text + "\n" + prose << block({finding()}) << "";
        QTest::newRow("two P1, one made minor")
            << "- [P1] a.ts:1: loses money.\n- [P1] b.ts:2: loses more.\n" + prose
            << block({finding("p1"), second()}) << "";
    }

    // A severity is not named by saying there is none of it, nor by a finding that is settled.
    void aMinorReviewThatRulesOutSeriousFindingsIsGraded() {
        QFETCH(QString, line);
        answer(line + "\n" + prose);
        QCOMPARE(asked(), 2);
        answer(block({finding()}));
        QVERIFY(!task().reviewFindings->legacy);
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
    }
    void aMinorReviewThatRulesOutSeriousFindingsIsGraded_data() {
        QTest::addColumn<QString>("line");
        for (const char* line : {"No P0 or P1 findings.",
                                 "No High or Critical findings remain.",
                                 "P0/P1: none.",
                                 "Summary: 0 High, 0 Medium, 1 Low.",
                                 "High: 0, Medium: 0, Low: 1",
                                 "| High | 0 |",
                                 "- **High**: none.",
                                 "Không có lỗi P0/P1.",
                                 "- High: không có.",
                                 "Mức nghiêm trọng: thấp.",
                                 "A high-level helper would read better.",
                                 "- **H1, High.** `web/cart.ts:2` — fixed in abc1234.",
                                 "- **H1 (High), web/cart.ts:2:** ✅ **đã sửa.**",
                                 "The unknown column is dropped.",
                                 "- _L2 (Low)_, web/cart.ts:5: unknown keys are dropped.",
                                 "The high_water_mark name is long.",
                                 "Hiệu năng cao hơn trước.",
                                 "No P0, P1 or unknown findings.",
                                 "It breaks no mandatory rule.",
                                 "mandatory_rule: false",
                                 "Không vi phạm quy tắc bắt buộc."})
            QTest::newRow(line) << QString::fromUtf8(line);
        // An unreadable block that is minor in every word it has.
        QJsonObject minor = finding();
        minor.remove("scope");
        QTest::newRow("minor block")
            << block({minor}).replace(":false", ":\n        false").replace(":\"p2\"", ": \"p2\"");
    }

    // Only the answer to the question itself counts, and only once.
    void aLateAnswerChangesNothing() {
        const QString review = request();
        answer(prose);
        const QString question = request();
        teams_->reviewFinished("rev", review, "Verdict: no findings", true);
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(request(), question);
        answer({}, "no_reply");
        teams_->reviewFinished("rev", question, block({finding()}), false);
        verifyRecordedWithoutSeverities();
    }

    // The question could not be stored for its reviewer.
    void aQuestionThatCannotBeSentRecordsTheVerdict() {
        host_.postError = "not now";
        answer(prose);
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(task().round, 1);
        QVERIFY(request().isEmpty());
        QCOMPARE(updates("verdict", "also when asked again"), 1);
    }

    void theQuestionFailingLaterRecordsTheVerdict() {
        answer(prose);
        teams_->severitiesRequestFailed("rev", "another", "stale_team_work");
        QCOMPARE(task().state, state::inReview);
        teams_->severitiesRequestFailed("rev", request(), "reviewer_unsupported");
        verifyRecordedWithoutSeverities();
    }
    // Only a question about severities ends this way; an ordinary review stays as it was.
    void anOrdinaryReviewIsNotEndedByAFailedDelivery() {
        const QString review = request();
        teams_->severitiesRequestFailed("rev", review, "reviewer_unsupported");
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(request(), review);
    }

    void aRestartNeverLosesTheVerdict() {
        QFETCH(QString, stored);
        QFETCH(bool, waits);
        answer(prose);
        const QString question = request();
        if (!stored.isEmpty())
            QVERIFY(store(stored));
        reload();
        if (!waits) {
            verifyRecordedWithoutSeverities();
            if (stored == "delivered")
                QCOMPARE(journal_->agentMessage(question)->state, QStringLiteral("failed"));
            reload();
            QCOMPARE(updates("verdict"), 1);
            return;
        }
        // It is still on its way: its answer counts after the restart.
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(request(), question);
        QCOMPARE(asked(), 2);
        answer(block({finding()}));
        QCOMPARE(task().state, state::inProgress);
        QVERIFY(!task().reviewFindings->legacy);
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().round, 1);
    }
    void aRestartNeverLosesTheVerdict_data() {
        QTest::addColumn<QString>("stored");
        QTest::addColumn<bool>("waits");
        QTest::newRow("its turn was running") << "delivered" << false;
        QTest::newRow("its answer was not recorded") << "answered" << false;
        QTest::newRow("it failed") << "failed" << false;
        QTest::newRow("it was never stored") << "" << false;
        QTest::newRow("queued") << "queued" << true;
        QTest::newRow("held") << "held" << true;
    }

    void aQuestionStillInTheOutboxIsSentAfterARestart() {
        teams_->setDeferSending(true);
        answer(prose);
        const QString question = request();
        QCOMPARE(asked(), 1);
        QVERIFY(!team().outbox.isEmpty());
        reload();
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(request(), question);
        QTRY_COMPARE(asked(), 2);
        QCOMPARE(sentTo("rev").last().id, question);
        answer(block({finding()}));
        QCOMPARE(task().state, state::inProgress);
        QVERIFY(!task().reviewFindings->legacy);
    }

    void aPausedTeamAsksWhenItGoesOn() {
        QVERIFY(teams_->update(team_, {{"paused", true}}, "user").ok());
        answer(prose);
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(asked(), 1);
        reload();
        QCOMPARE(task().state, state::inReview);
        QVERIFY(teams_->update(team_, {{"paused", false}}, "user").ok());
        QTRY_COMPARE(asked(), 2);
        answer(block({finding()}));
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
    }

    // The kept verdict is the daemon's own state: clients never see it.
    void clientsDoNotReceiveTheKeptVerdict() {
        answer(prose);
        const auto stored = QJsonDocument(toJson(team())).toJson();
        QVERIFY(stored.contains("the total is stale"));
        const auto sent =
            QJsonDocument(teams_->teamJson(team()).value("reviews").toArray()).toJson();
        QVERIFY(!sent.contains("the total is stale"));
        QVERIFY(sent.contains(id_.toUtf8()));
    }

    // On a pull request the verdict is its one comment; the severities are the board's.
    void aPullRequestGetsTheVerdictOnce() {
        QVERIFY(teams_->update(team_, {{"review_place", "pull_request"}}, "user").ok());
        startOver(pullRequest);
        const auto before = asked();
        answer(prose);
        QCOMPARE(host_.comments.size(), 1);
        QCOMPARE(asked(), before + 1);
        // Kept through a restart with the comment it was posted as.
        QVERIFY(store("queued"));
        reload();
        answer(block({finding()}));
        QCOMPARE(host_.comments.size(), 1);
        QVERIFY(last("verdict")->data.value("comment_url").toString().startsWith(pullRequest));
        QCOMPARE(task().state, state::inProgress);
    }

    // The daemon stops while GitHub is asked: the request is answered, and the answer was only
    // in the call that waited. The verdict is on the board after the restart, not posted twice.
    void aRestartWhileTheCommentIsPostedKeepsTheVerdict() {
        QFETCH(QString, verdict);
        QFETCH(QString, after);
        QVERIFY(teams_->update(team_, {{"review_place", "pull_request"}}, "user").ok());
        startOver(pullRequest);
        const QString review = request();
        const auto before = asked();
        const int told = updates("verdict");
        QVERIFY(store("answered"));
        host_.holdAnswers = true;
        answer(verdict);
        QCOMPARE(host_.comments.size(), 1);
        QCOMPARE(task().state, state::inReview);
        QVERIFY(!QJsonDocument(teams_->teamJson(team()).value("reviews").toArray())
                     .toJson()
                     .contains("posting"));
        reload();
        host_.held.clear();
        host_.holdAnswers = false;
        QCOMPARE(host_.comments.size(), 1);
        QCOMPARE(task().round, 1);
        QVERIFY(request() != review);
        if (after == "asked") {
            // Findings without severities: the reviewer is asked for them, as without a restart.
            QCOMPARE(task().state, state::inReview);
            QCOMPARE(asked(), before + 1);
            answer(block({finding()}));
            QCOMPARE(task().state, state::inProgress);
            // The answer is milder than the block past the cut.
            QCOMPARE(task().reviewFindings->legacy, verdict.contains("p1"));
        } else {
            QCOMPARE(asked(), before);
            QCOMPARE(task().state, after);
            if (verdict.contains("p1"))
                QCOMPARE(task().reviewFindings->findings.first().severity, QStringLiteral("p1"));
        }
        QCOMPARE(last("verdict")->data.value("comment_error").toString(),
                 QStringLiteral("daemon_restart"));
        QCOMPARE(last("verdict")->data.value("place").toString(), QStringLiteral("board"));
        // Recorded once.
        const QString state = task().state;
        reload();
        QCOMPARE(task().state, state);
        QCOMPARE(updates("verdict"), told + 1);
    }
    void aRestartWhileTheCommentIsPostedKeepsTheVerdict_data() {
        QTest::addColumn<QString>("verdict");
        QTest::addColumn<QString>("after");
        const QString far = (QString(400, QLatin1Char('x')) + "\n").repeated(60);
        QTest::newRow("no findings") << "Fine.\nVerdict: no findings" << state::ready;
        QTest::newRow("graded") << block({finding()}) + "\n" + prose << state::inProgress;
        QTest::newRow("a block past the cut")
            << prose + "\n" + far + block({finding("p1")}) + "\nVerdict: findings"
            << state::inProgress;
        QTest::newRow("prose") << prose << "asked";
        QTest::newRow("cut to a valid block")
            << prose + "\n" + block({finding()}) + "\n" + far + block({finding("p1")}) << "asked";
    }

    // An answer that never reached the board, with nothing stored of it, interrupts the review
    // instead of leaving the task In review for good.
    void aRestartAfterAnUnrecordedAnswerDoesNotStrandTheTask() {
        QVERIFY(store("answered"));
        reload();
        QCOMPARE(task().state, state::blocked);
        QCOMPARE(task().reviewBlock, QStringLiteral("review_interrupted"));
        QCOMPARE(task().round, 0);
        QVERIFY(request().isEmpty());
    }

    // Work handed over by its pull request alone names no commit a severity could be bound to:
    // nobody is asked for one, and the line says why the finding blocks.
    void aTaskWithoutAFullCommitIsNotAsked() {
        startOver(pullRequest);
        answer("Verdict: findings", "turn_interrupted");
        host_.heads[task().branch] = task().baseCommit;
        QVERIFY(teams_->moveTask(team_, id_, state::inProgress, "dev1").ok());
        QVERIFY(teams_->moveTask(team_, id_, state::inReview, "dev1").ok());
        QVERIFY(task().headCommit.isEmpty());
        const auto before = asked();
        answer(block({finding()}) + "\n" + prose);
        QCOMPARE(asked(), before);
        QCOMPARE(task().state, state::inProgress);
        QVERIFY(task().reviewFindings->legacy);
        QCOMPARE(updates("verdict", "names no full commit"), 1);
    }

    void anUnreadableBranchKeepsTheVerdictAndAChangedOneVoidsTheRound() {
        answer(prose);
        teams_->reviewTampered(
            "rev", request(),
            {QJsonObject{{"field", "worktree"}, {"before", "readable"}, {"after", "unreadable"}}});
        verifyRecordedWithoutSeverities();
        QVERIFY(handBack(fix_).ok());
        answer(prose);
        teams_->reviewTampered(
            "rev", request(),
            {QJsonObject{{"field", "head"}, {"before", "aaa"}, {"after", "bbb"}}});
        QCOMPARE(task().state, state::blocked);
        QCOMPARE(task().reviewBlock, QStringLiteral("review_tampered"));
        QVERIFY(request().isEmpty());
    }

    // The option does not reach these: the reviewer sees the fix, or the leader decides.
    void aFindingThatMustBeReviewedAgainIs() {
        QFETCH(bool, option);
        QFETCH(QJsonObject, graded);
        QFETCH(bool, sameCommit);
        if (!option)
            QVERIFY(teams_->update(team_, {{"developer_fixes_minor", false}}, "user").ok());
        answer(prose);
        answer(block({graded}));
        QCOMPARE(task().state, state::inProgress);
        QVERIFY(!task().reviewFindings->legacy);
        const auto before = asked();
        QVERIFY(handBack(sameCommit ? reviewed_ : fix_).ok());
        QCOMPARE(task().state, state::inReview);
        QCOMPARE(asked(), before + 1);
        QVERIFY(sentTo("rev").last().body.contains("(round 2 of 2)"));
        QVERIFY(!task().mergeOffered);
    }
    void aFindingThatMustBeReviewedAgainIs_data() {
        QTest::addColumn<bool>("option");
        QTest::addColumn<QJsonObject>("graded");
        QTest::addColumn<bool>("sameCommit");
        QTest::newRow("option off") << false << finding() << false;
        QTest::newRow("p0") << true << finding("p0") << false;
        QTest::newRow("p1") << true << finding("p1") << false;
        QTest::newRow("unknown severity") << true << finding("unknown") << false;
        QTest::newRow("unknown impact") << true << finding("p2", "unknown") << false;
        QTest::newRow("mandatory rule") << true << finding("p2", "behavior", true) << false;
        QTest::newRow("reviewed commit again") << true << finding() << true;
    }

    // One serious finding takes the minor ones along.
    void aSeriousFindingAmongMinorOnesIsReviewedAgain() {
        answer(prose);
        QJsonObject serious = finding("p1");
        serious["id"] = "h1";
        answer(block({finding(), serious}));
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::inReview);
    }

    // The last allowed pass leaves none for the fix, which needs none.
    void theLastPassStillSendsAMinorFixToReady() {
        QVERIFY(teams_->update(team_, {{"max_rounds", 1}}, "user").ok());
        startOver();
        QVERIFY(sentTo("rev").last().body.contains("last review pass"));
        answer(prose);
        // A requirement is not kept on the task at the limit, so somebody has to fix it.
        answer(block({finding("p2", "requirement")}));
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(task().round, 1);
        QCOMPARE(updates("round_limit"), 0);
        const auto before = asked();
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
        QCOMPARE(task().round, 1);
        QCOMPARE(asked(), before);
        QVERIFY(task().mergeOffered);
    }

    // The limit was lowered while the developer worked: its fix still needs no pass.
    void aLoweredLimitDoesNotStopAMinorFix() {
        answer(prose);
        answer(block({finding()}));
        QVERIFY(teams_->update(team_, {{"max_rounds", 1}}, "user").ok());
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
    }

    // Ready without a reviewer needs every criterion met, so the developer hears it at once.
    void aFixWithAnOpenCriterionIsRefused() {
        answer(prose);
        answer(block({finding()}));
        QVERIFY(met(false));
        const TeamResult refused = handBack(fix_);
        QVERIFY(refused.error);
        QCOMPARE(refused.error->code, QStringLiteral("acceptance_incomplete"));
        QCOMPARE(task().state, state::inProgress);
        QCOMPARE(task().headCommit, reviewed_);
        QVERIFY(met(true));
        QVERIFY(handBack(fix_).ok());
        QCOMPARE(task().state, state::ready);
    }

    // Nobody checks the fix after the developer, so its record of the checks is needed: a note
    // since the verdict, by the developer, that names the commit handed back.
    void aFixWithoutARecordOfItsChecksIsRefused() {
        QVERIFY(note("Cart tests on ccccccc: 12 passed."));
        answer(prose);
        answer(block({finding()}));
        const auto refused = [&](const TeamResult& result) {
            return result.error && result.error->code == QStringLiteral("verification_missing") &&
                   result.error->message.contains(fix_.left(9)) &&
                   task().state == state::inProgress && task().headCommit == reviewed_;
        };
        // The note above is older than the verdict.
        QVERIFY(refused(handBack(fix_, {})));
        QVERIFY(note("I start on the finding."));
        QVERIFY(refused(handBack(fix_, {})));
        QVERIFY(refused(handBack(fix_, "Fixed.")));
        // Checked on the reviewed commit, not on the fix.
        QVERIFY(note("Cart tests on aaaaaaaaa: 12 passed."));
        QVERIFY(refused(handBack(fix_, {})));
        QVERIFY(note("Cart tests on ccccccccc: 12 passed.", "lead"));
        QVERIFY(refused(handBack(fix_, {})));
        // The commit alone says nothing of a check.
        QVERIFY(refused(handBack(fix_, fix_)));
        // The question that team_task_update passes along is not recorded.
        host_.heads[task().branch] = fix_;
        QVERIFY(refused(teams_->moveTask(team_, id_, state::inReview, "dev1",
                                         "Cart tests on ccccccccc: 12 passed.")));
        QVERIFY(updates("merge_ready") == 0 && !task().mergeOffered);
        // As team_task_update does it, with a long note that names the commit at its end.
        QVERIFY(note(QString(3000, QLatin1Char('x')) + "\nCart tests on ccccccccc: 12 passed."));
        QVERIFY(handBack(fix_, {}).ok());
        QCOMPARE(task().state, state::ready);
        QVERIFY(task().mergeOffered);
    }
    // A fix that goes to the reviewer needs no such note.
    void aReviewedFixNeedsNoRecord() {
        answer(prose);
        answer(block({finding("p1")}));
        QVERIFY(handBack(fix_, {}).ok());
        QCOMPARE(task().state, state::inReview);
    }

    // The developer's own tool, a real repository and a stand-in reviewer that states its p2
    // finding when asked: a question sent with the handback is no record of the checks.
    void theToolTakesOnlyANoteAsTheRecord() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open(true));
        const auto git = [](const QString& directory, const QStringList& arguments) {
            QProcess process;
            process.setWorkingDirectory(directory);
            process.start("git",
                          QStringList{"-c", "user.email=t@example.com", "-c", "user.name=T"} +
                              arguments);
            if (!process.waitForFinished(15000) || process.exitCode() != 0)
                return QString{};
            return QString::fromUtf8(process.readAllStandardOutput()).trimmed() + ".";
        };
        const QString repository = fixture.directory.filePath("shop");
        QVERIFY(QDir().mkpath(repository));
        QVERIFY(!git(repository, {"init", "-q", "-b", "integration"}).isEmpty());
        QVERIFY(!git(repository, {"commit", "-q", "--allow-empty", "-m", "start"}).isEmpty());
        const auto command = [&](const QString& type, const QJsonObject& payload) {
            return fixture.host->handleCommand(agent_test::request(type, payload), "desktop-test");
        };
        const QJsonObject created = command(
            "team.create",
            {{"repository", repository},
             {"name", "Shop"},
             {"integration_branch", "integration"},
             {"plan", QJsonObject{{"leader", QJsonObject{{"provider", "codex"}}},
                                  {"developers", QJsonObject{{"count", 1}, {"provider", "codex"}}},
                                  {"reviewer", QJsonObject{{"provider", "claude"}}}}}});
        QVERIFY2(created.value("ok").toBool(), qPrintable(agent_test::text(created)));
        const QString teamId = created.value("team").toObject().value("id").toString();
        const QString developer = created.value("team")
                                      .toObject()
                                      .value("members")
                                      .toArray()
                                      .at(1)
                                      .toObject()
                                      .value("session_id")
                                      .toString();
        QVERIFY(command("team.task.create", {{"team_id", teamId}, {"title", "Cart with-findings"}})
                    .value("ok")
                    .toBool());
        const QJsonObject assigned = command(
            "team.task.assign", {{"team_id", teamId}, {"task_id", "T-1"}, {"owner", developer}});
        QVERIFY2(assigned.value("ok").toBool(), qPrintable(agent_test::text(assigned)));
        const QString worktree = assigned.value("task").toObject().value("worktree").toString();
        QTRY_VERIFY_WITH_TIMEOUT(fixture.count(developer, "turn.completed") >= 1, 8000);
        const auto now = [&] {
            return command("team.get", {{"team_id", teamId}})
                .value("team")
                .toObject()
                .value("tasks")
                .toArray()
                .first()
                .toObject();
        };
        const auto update = [&](QJsonObject payload) {
            payload.insert("task_id", "T-1");
            return fixture.agents(developer, "agents.team_task_update", payload);
        };
        QVERIFY(update({{"state", "in_progress"}}).value("ok").toBool());
        QVERIFY(!git(worktree, {"commit", "-q", "--allow-empty", "-m", "Cart"}).isEmpty());
        QVERIFY(update({{"state", "in_review"}}).value("ok").toBool());
        QTRY_COMPARE_WITH_TIMEOUT(now().value("round").toInt(), 1, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(now().value("state").toString(), QStringLiteral("in_progress"),
                                  10000);

        QVERIFY(!git(worktree, {"commit", "-q", "--allow-empty", "-m", "Fix"}).isEmpty());
        const QString head = git(worktree, {"rev-parse", "HEAD"}).left(40);
        for (const QString& question : {head, "Cart tests on " + head + ": 12 passed."}) {
            const QJsonObject refused = update({{"state", "in_review"}, {"question", question}});
            QCOMPARE(refused.value("error_code").toString(),
                     QStringLiteral("verification_missing"));
            QCOMPARE(now().value("state").toString(), QStringLiteral("in_progress"));
        }
        const QJsonObject closed =
            update({{"state", "in_review"}, {"note", "Cart tests on " + head + ": 12 passed."}});
        QVERIFY2(closed.value("ok").toBool(), qPrintable(agent_test::text(closed)));
        QCOMPARE(now().value("state").toString(), QStringLiteral("ready"));
        QCOMPARE(now().value("round").toInt(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.host->teamChecksPending(), 30000);
    }

    // The real broker: a question it cannot deliver ends, and the team hears of it.
    void aQuestionTheBrokerCannotDeliverReachesTheTeam() {
        agent_test::Fixture fixture;
        QVERIFY(fixture.open());
        // A Codex conversation without Full access cannot review.
        const QString reviewer = fixture.start("codex", "reviewer");
        QTRY_COMPARE_WITH_TIMEOUT(fixture.count(reviewer, "turn.completed"), 1, 5000);
        FakeHost board;
        for (const QString& id : {"lead", "dev1", "dev2"})
            board.add(id);
        // It could review when the team was made.
        board.add(reviewer, "claude");
        fixture.host.reset();
        qint64 teamId = 0;
        QString taskId;
        QString question;
        {
            TeamCoordinator teams(fixture.journal.get(), &board);
            teams.load();
            teams.setQuietPeriod(3600000);
            Team team = standardTeam();
            for (Member& member : team.members)
                if (member.role == role::reviewer)
                    member.sessionId = reviewer;
            const TeamResult created = teams.create(team, "user");
            QVERIFY(created.ok());
            teamId = created.teamId;
            QVERIFY(teams
                        .createTask(teamId,
                                    {.title = "Cart", .lane = "Web", .criteria = {"Adds one"}},
                                    "lead", &taskId)
                        .ok());
            QVERIFY(teams.assignTask(teamId, taskId, "dev1", "lead").ok());
            QVERIFY(teams.moveTask(teamId, taskId, state::inProgress, "dev1").ok());
            QVERIFY(teams.moveTask(teamId, taskId, state::inReview, "dev1").ok());
            teams.reviewFinished(reviewer, firstReviews(*teams.team(teamId)).message, prose, false);
            question = firstReviews(*teams.team(teamId)).message;
            QVERIFY(!question.isEmpty());
        }
        QVERIFY(fixture.journal->insertAgentMessage({.id = question,
                                                     .chainId = question,
                                                     .toSession = reviewer,
                                                     .toGeneration = 1,
                                                     .kind = "review",
                                                     .expectReply = true,
                                                     .state = "queued",
                                                     .createdAt = nowIso()}));
        fixture.restart();
        QTRY_COMPARE_WITH_TIMEOUT(fixture.journal->agentMessage(question)->state,
                                  QStringLiteral("failed"), 5000);
        const auto told = [&] {
            const auto updates = fixture.journal->teamUpdates(teamId, false, 100);
            return std::any_of(updates.cbegin(), updates.cend(), [&](const auto& update) {
                return update.kind == "verdict" && update.taskId == taskId &&
                       update.text.contains("also when asked again");
            });
        };
        QTRY_VERIFY_WITH_TIMEOUT(told(), 5000);
    }
};

QTEST_GUILESS_MAIN(TeamSeveritiesTest)
#include "TeamSeveritiesTest.moc"
