// SPDX-License-Identifier: MPL-2.0
// What Attention lists, from the rows, team documents, jobs and pull requests of one machine:
// one entry a conversation, its most urgent fact first, and nothing guessed about ownership.
#include "AttentionFixtures.h"
#include "attention/AttentionMemory.h"
#include "attention/AttentionQuestions.h"

#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>

using namespace faifocode;
using namespace faifocode::attention;
using namespace faifocode::attention::fixtures;

namespace {

Source sourceOf(const QVector<SidebarRepository>& repositories,
                const QList<QJsonObject>& teams = {}) {
    Source source{.machineId = "local", .machineName = "This Mac", .repositories = repositories};
    for (const QJsonObject& team : teams)
        source.teams.insert(team.value("id").toString(), team);
    return source;
}

const Entry* find(const QList<Entry>& entries, const QString& key) {
    const auto found = std::find_if(entries.cbegin(), entries.cend(),
                                    [&key](const Entry& entry) { return entry.key == key; });
    return found == entries.cend() ? nullptr : &*found;
}

QList<Kind> kinds(const Entry& entry) {
    QList<Kind> result;
    for (const Fact& fact : entry.facts)
        result.append(fact.kind);
    return result;
}

} // namespace

class AttentionModelTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        directory_ = std::make_unique<QTemporaryDir>();
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory_->path());
        QSettings().setValue("attention/since", 500);
    }

    // A source's code is said as a sentence; its own words stay as they are.
    void aReasonIsWrittenAsASentence() {
        QCOMPARE(reasonSentence("pr_closed"), QString("The pull request was closed"));
        QCOMPARE(reasonSentence("disk_full"),
                 QString("It ended for a reason this version cannot name"));
        QCOMPARE(reasonSentence("The model is not available"),
                 QString("The model is not available"));
    }

    void eachStateHasItsGroup() {
        const auto entries =
            project(sourceOf({repository(
                        "/work/shop",
                        {conversation("s1", "Asks", {{"needsInput", true}}),
                         conversation("s2", "Decides", {{"awaitingReply", true}}),
                         conversation("s3", "Fails", {{"status", "Error: no access"}}),
                         conversation("s4", "Done", {{"seen", false}}), conversation("s5", "Read"),
                         conversation("s6", "Works", {{"running", true}})})}),
                    {}, Memory());
        QCOMPARE(entries.size(), 4);
        QCOMPARE(find(entries, "local/s1")->primary().kind, Kind::Question);
        QCOMPARE(find(entries, "local/s1")->group(), Group::NeedsReply);
        QCOMPARE(find(entries, "local/s2")->group(), Group::NeedsReply);
        QCOMPARE(find(entries, "local/s3")->primary().kind, Kind::Error);
        QCOMPARE(find(entries, "local/s3")->group(), Group::NeedsReview);
        QCOMPARE(find(entries, "local/s4")->group(), Group::Results);
        QCOMPARE(entries.constLast().key, QStringLiteral("local/s4"));
    }

    // A machine that does not say what was read, or a conversation being read, is no result.
    void onlyAKnownUnreadResultIsListed() {
        QVariantMap unknown = conversation("s1", "Relay row");
        unknown.remove("seen");
        QCOMPARE(project(sourceOf({repository(
                             "/work/shop",
                             {unknown,
                              conversation("s2", "Open", {{"seen", false}, {"selected", true}})})}),
                         {}, Memory())
                     .size(),
                 0);
    }

    void aDroppedConnectionIsNotAFailure() {
        QCOMPARE(
            project(sourceOf({repository(
                        "/work/shop",
                        {conversation("s1", "Lost", {{"status", "Error: daemon disconnected"}})})}),
                    {}, Memory())
                .size(),
            0);
    }

    void aConversationListedTwiceIsOneEntry() {
        const auto row = conversation("s1", "Asks", {{"needsInput", true}});
        const auto entries = project(
            sourceOf({repository("/work/shop", {row, row}), repository("/work/other", {row})}), {},
            Memory());
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.constFirst().facts.size(), 1);
    }

    // The same session id, number, title and path on two machines stay two entries.
    void machinesNeverShareAnEntry() {
        Source here = sourceOf(
            {repository("/work/shop", {conversation("s1", "Same", {{"needsInput", true}})})});
        Source there = here;
        there.machineId = "linux";
        QVERIFY(project(here, {}, Memory()).constFirst().key !=
                project(there, {}, Memory()).constFirst().key);
    }

    // A question keeps the lead when a job fails and a pull request needs a look; nothing is lost.
    void aQuestionStaysFirst() {
        const auto row =
            conversation("s1", "Busy",
                         {{"needsInput", true},
                          {"failedJobs", QVariantList{failedJob("job-1", "Run tests", 9000)}}});
        auto request = pullRequest(4, "abc");
        request.ci = WorkspacePullRequest::Ci::Failed;
        request.conflict = true;
        const auto entries = project(sourceOf({repository("/work/shop", {row})}),
                                     {{.checkout = "/work/shop", .rows = {request}}}, Memory());
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.constFirst().group(), Group::NeedsReply);
        QCOMPARE(kinds(entries.constFirst()),
                 (QList<Kind>{Kind::Question, Kind::PullRequest, Kind::Job}));
        QCOMPARE(entries.constFirst().facts.at(1).detail, QStringLiteral("CI failed · Conflicts"));
        QCOMPARE(entries.constFirst().facts.at(2).reference, QStringLiteral("job-1"));
    }

    void severalPullRequestsStayOnTheirConversation() {
        auto first = pullRequest(4, "abc");
        first.ci = WorkspacePullRequest::Ci::Failed;
        auto second = pullRequest(5, "abc");
        second.changesRequested = true;
        auto merged = pullRequest(6, "abc");
        merged.state = WorkspacePullRequest::State::Merged;
        merged.ci = WorkspacePullRequest::Ci::Failed;
        const PullRequestScope scope{.checkout = "/work/shop",
                                     .rows = {first, second, merged, first}};
        const auto entries =
            project(sourceOf({repository("/work/shop", {conversation("s1", "Idle")})}),
                    {scope, scope}, Memory());
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.constFirst().facts.size(), 2);
        QCOMPARE(entries.constFirst().group(), Group::NeedsReview);
    }

    void aPullRequestThatIsOnlyOpenDoesNotWait() {
        auto request = pullRequest(4, "abc");
        request.ci = WorkspacePullRequest::Ci::Passed;
        QCOMPARE(project(sourceOf({repository("/work/shop", {conversation("s1", "Idle")})}),
                         {{.checkout = "/work/shop", .rows = {request}}}, Memory())
                     .size(),
                 0);
    }

    // Comments there at first sight are not news; later ones are, until they are opened.
    void commentsAreNewAfterTheFirstSight() {
        auto request = pullRequest(4, "abc");
        request.commentsKnown = true;
        request.commentTimes = {"2026-12-20T09:00:00Z"};
        const auto source = sourceOf({repository("/work/shop", {conversation("s1", "Idle")})});
        Memory memory;
        const auto list = [&] {
            return project(source, {{.checkout = "/work/shop", .rows = {request}}}, memory);
        };
        QCOMPARE(list().size(), 0);
        memory.meetComments(pullRequestKey(request), request.commentTimes);
        QCOMPARE(list().size(), 0);
        request.commentTimes += {"2026-12-20T10:00:00Z", "2026-12-20T11:00:00Z"};
        QCOMPARE(list().constFirst().primary().detail, QStringLiteral("2 new comments"));
        QVERIFY(memory.readComments(pullRequestKey(request), request.commentTimes));
        QCOMPARE(list().size(), 0);
        // Another start of the app remembers it.
        QCOMPARE(Memory().newComments(pullRequestKey(request), request.commentTimes), 0);
    }

    void aSourceThatFailedKeepsItsFactsAsStale() {
        auto request = pullRequest(4, "abc");
        request.ci = WorkspacePullRequest::Ci::Failed;
        const auto entries =
            project(sourceOf({repository("/work/shop", {conversation("s1", "Idle")})}),
                    {{.checkout = "/work/shop", .rows = {request}, .stale = true}}, Memory());
        QVERIFY(entries.constFirst().primary().stale);
    }

    // Two conversations in one checkout: the one that owns the worktree has its pull request;
    // with no owner the user picks, and the entry is still one.
    void aSharedCheckoutIsNotGuessed() {
        auto request = pullRequest(4, "abc");
        request.ci = WorkspacePullRequest::Ci::Failed;
        const QList<PullRequestScope> scopes{{.checkout = "/work/shop", .rows = {request}}};
        auto entries = project(sourceOf({repository("/work/shop", {conversation("s1", "One"),
                                                                   conversation("s2", "Two")})}),
                               scopes, Memory());
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.constFirst().key, QStringLiteral("local/pull/acme/shop#4"));
        QCOMPARE(entries.constFirst().choices.size(), 2);
        QVERIFY(entries.constFirst().sessionId.isEmpty());

        entries =
            project(sourceOf({repository("/work/shop",
                                         {conversation("s1", "One"),
                                          conversation("s2", "Two", {{"ownsWorktree", true}})})}),
                    scopes, Memory());
        QCOMPARE(entries.constFirst().key, QStringLiteral("local/s2"));

        // An agent's conversation works for the one that started it.
        entries = project(sourceOf({repository(
                              "/work/shop", {conversation("s1", "One"),
                                             conversation("s2", "Child", {{"spawnedBy", "s1"}})})}),
                          scopes, Memory());
        QCOMPARE(entries.constFirst().key, QStringLiteral("local/s1"));
    }

    void aTeamsDecisionsAndPullRequestsReachTheirPeople() {
        const SidebarTeam folder{
            .id = "7",
            .name = "Checkout",
            .openDecisions = 2,
            .members = {
                conversation("lead", "Lead", {{"needsInput", true}, {"teamDecision", true}}),
                conversation("dev1", "Dev 1"), conversation("dev2", "Dev 2")}};
        const auto document = team(
            "7", {task("T-2", "dev1", "4"), task("T-3", "dev2", "5"), task("T-4", "dev1", "5")},
            {decision("D-1", "Ship it?"), decision("D-2", "Which colour?"),
             decision("D-3", "Settled", "answered")});
        auto single = pullRequest(4, "abc", {"T-2"});
        single.ci = WorkspacePullRequest::Ci::Failed;
        auto shared = pullRequest(5, "def", {"T-3", "T-4"});
        shared.changesRequested = true;
        auto unknown = pullRequest(6, "fed", {"T-99"});
        unknown.conflict = true;
        const auto entries =
            project(sourceOf({repository("/work/shop", {}, {folder})}, {document}),
                    {{.teamId = "7", .rows = {single, shared, unknown}}}, Memory());
        QCOMPARE(entries.size(), 3);
        const auto* lead = find(entries, "local/lead");
        QVERIFY(lead);
        // The decisions by id, and no question for the sidebar's mark of the same decisions.
        QCOMPARE(kinds(*lead), (QList<Kind>{Kind::Decision, Kind::Decision, Kind::PullRequest}));
        QStringList references{lead->facts.at(0).reference, lead->facts.at(1).reference};
        references.sort();
        QCOMPARE(references, (QStringList{"D-1", "D-2"}));
        QCOMPARE(lead->group(), Group::NeedsReply);
        QCOMPARE(find(entries, "local/dev1")->primary().reference, QStringLiteral("acme/shop#4"));
        const auto* choose = find(entries, "local/pull/acme/shop#5");
        QVERIFY(choose);
        QCOMPARE(choose->teamId, QStringLiteral("7"));
        QVERIFY(choose->sessionId.isEmpty());
        QCOMPARE(choose->group(), Group::NeedsReview);
    }

    void aLeadersOwnQuestionStaysBesideTheDecision() {
        const SidebarTeam folder{.id = "7",
                                 .name = "Checkout",
                                 .openDecisions = 1,
                                 .members = {conversation("lead", "Lead", {{"needsInput", true}})}};
        const auto entries = project(sourceOf({repository("/work/shop", {}, {folder})},
                                              {team("7", {}, {decision("D-1", "Ship it?")})}),
                                     {}, Memory());
        QCOMPARE(entries.size(), 1);
        QCOMPARE(kinds(entries.constFirst()), (QList<Kind>{Kind::Question, Kind::Decision}));
    }

    void aTeamWithoutItsLeaderKeepsTheDecision() {
        const SidebarTeam folder{.id = "7", .name = "Checkout", .openDecisions = 1};
        const auto entries = project(sourceOf({repository("/work/shop", {}, {folder})},
                                              {team("7", {}, {decision("D-1", "Ship it?")})}),
                                     {}, Memory());
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.constFirst().key, QStringLiteral("local/team/7"));
        QCOMPARE(entries.constFirst().teamId, QStringLiteral("7"));
    }

    // The team and a checkout name #4 at two commits. The one read last from GitHub decides,
    // whichever of the two it is and whichever is listed first.
    void theLastVerifiedCommitDecides_data() {
        QTest::addColumn<bool>("checkoutIsNewer");
        QTest::addColumn<bool>("checkoutFirst");
        QTest::newRow("checkout-after-team") << true << false;
        QTest::newRow("checkout-after-team-listed-first") << true << true;
        QTest::newRow("team-after-checkout") << false << false;
        QTest::newRow("team-after-checkout-listed-first") << false << true;
    }

    void theLastVerifiedCommitDecides() {
        QFETCH(bool, checkoutIsNewer);
        QFETCH(bool, checkoutFirst);
        const SidebarTeam folder{
            .id = "7", .name = "Checkout", .members = {conversation("dev1", "Dev 1")}};
        const auto source = sourceOf({repository("/work/shop", {}, {folder})},
                                     {team("7", {task("T-2", "dev1", "4")})});
        using Ci = WorkspacePullRequest::Ci;
        const auto list = [&](const Ci older, const Ci newer, const bool olderIsStale = false) {
            auto recorded = pullRequest(4, checkoutIsNewer ? "old" : "new", {"T-2"});
            recorded.ci = checkoutIsNewer ? older : newer;
            recorded.readAt = checkoutIsNewer ? 1000 : 2000;
            auto found = pullRequest(4, checkoutIsNewer ? "new" : "old");
            found.ci = checkoutIsNewer ? newer : older;
            found.readAt = checkoutIsNewer ? 2000 : 1000;
            QList<PullRequestScope> scopes{
                {.teamId = "7", .rows = {recorded}, .stale = olderIsStale && checkoutIsNewer},
                {.checkout = "/work/shop",
                 .rows = {found},
                 .stale = olderIsStale && !checkoutIsNewer}};
            if (checkoutFirst)
                scopes.swapItemsAt(0, 1);
            return project(source, scopes, Memory());
        };
        QCOMPARE(list(Ci::Failed, Ci::Passed).size(), 0);
        for (const bool olderIsStale : {false, true}) {
            const auto entries = list(Ci::Passed, Ci::Failed, olderIsStale);
            QCOMPARE(entries.size(), 1);
            QCOMPARE(entries.constFirst().key, QStringLiteral("local/dev1"));
            QCOMPARE(entries.constFirst().facts.size(), 1);
            QVERIFY(!entries.constFirst().primary().stale);
            // Its team lists it, whatever the owner has checked out.
            QCOMPARE(entries.constFirst().primary().teamId, QStringLiteral("7"));
        }
    }

    // The later reading of one commit came without the conflict, which the earlier one has. A
    // reading of another commit has nothing to add but the comments.
    void aLaterReadingWithoutTheConflictDoesNotHideIt() {
        const SidebarTeam folder{
            .id = "7", .name = "Checkout", .members = {conversation("dev1", "Dev 1")}};
        const auto source = sourceOf({repository("/work/shop", {}, {folder})},
                                     {team("7", {task("T-2", "dev1", "4")})});
        auto recorded = pullRequest(4, "abc", {"T-2"});
        recorded.readAt = 1000;
        recorded.conflict = true;
        recorded.changesRequested = false;
        auto found = pullRequest(4, "abc");
        found.readAt = 2000;
        const auto list = [&] {
            return project(source,
                           {{.teamId = "7", .rows = {recorded}, .stale = true},
                            {.checkout = "/work/shop", .rows = {found}, .stale = true}},
                           Memory());
        };
        QCOMPARE(list().size(), 1);
        QCOMPARE(list().constFirst().primary().detail, QStringLiteral("Conflicts"));
        QVERIFY(list().constFirst().primary().stale);
        found.conflict = false;
        QCOMPARE(list().size(), 0);
        found.conflict.reset();
        found.head = "def";
        QCOMPARE(list().size(), 0);
    }

    // Two checkouts of no team name #4 at two commits: it waits in the conversation whose
    // checkout has the commit that was chosen, whichever checkout is listed first.
    void aPullRequestFollowsTheCheckoutOfItsCommit_data() {
        QTest::addColumn<bool>("newerFirst");
        QTest::newRow("newer-listed-first") << true;
        QTest::newRow("newer-listed-last") << false;
    }

    void aPullRequestFollowsTheCheckoutOfItsCommit() {
        QFETCH(bool, newerFirst);
        const auto source = sourceOf(
            {repository("/work/shop",
                        {conversation("s1", "Old work"),
                         conversation("s2", "New work",
                                      {{"path", "/work/new"}, {"executionPath", "/work/new"}})})});
        auto old = pullRequest(4, "old");
        old.readAt = 1000;
        auto recent = pullRequest(4, "new");
        recent.readAt = 2000;
        recent.ci = WorkspacePullRequest::Ci::Failed;
        const auto keysOf = [&] {
            QList<PullRequestScope> scopes{{.checkout = "/work/shop", .rows = {old}},
                                           {.checkout = "/work/new", .rows = {recent}}};
            if (newerFirst)
                scopes.swapItemsAt(0, 1);
            QStringList keys;
            for (const Entry& entry : project(source, scopes, Memory()))
                keys.append(entry.key);
            return keys;
        };
        QCOMPARE(keysOf(), QStringList{"local/s2"});

        // Both at one commit: reading them in turn does not move the entry.
        old = recent;
        const auto placed = keysOf();
        QCOMPARE(placed.size(), 1);
        old.readAt = 3000;
        QCOMPARE(keysOf(), placed);
        recent.readAt = 4000;
        QCOMPARE(keysOf(), placed);
    }

    // Three checkouts, two commits: the order they are listed in decides nothing.
    void theChosenReadingDoesNotDependOnTheOrder() {
        using Ci = WorkspacePullRequest::Ci;
        const auto scope = [](const QString& checkout, const QString& head, const qint64 readAt,
                              const Ci ci, const bool stale) {
            auto request = pullRequest(4, head);
            request.readAt = readAt;
            request.ci = ci;
            return PullRequestScope{.checkout = checkout, .rows = {request}, .stale = stale};
        };
        const QList<PullRequestScope> scopes{scope("/work/a", "one", 1000, Ci::Failed, false),
                                             scope("/work/b", "one", 3000, Ci::Failed, true),
                                             scope("/work/c", "two", 2000, Ci::Failed, false)};
        const auto source = sourceOf({repository(
            "/work/a",
            {conversation("s1", "A", {{"path", "/work/a"}, {"executionPath", "/work/a"}}),
             conversation("s2", "B", {{"path", "/work/b"}, {"executionPath", "/work/b"}}),
             conversation("s3", "C", {{"path", "/work/c"}, {"executionPath", "/work/c"}})})});
        QList<int> order{0, 1, 2};
        do {
            QList<PullRequestScope> listed;
            for (const int index : std::as_const(order))
                listed.append(scopes.at(index));
            const auto entries = project(source, listed, Memory());
            QCOMPARE(entries.size(), 1);
            QCOMPARE(entries.constFirst().key, QStringLiteral("local/s1"));
            QVERIFY(!entries.constFirst().primary().stale);
        } while (std::next_permutation(order.begin(), order.end()));
    }

    // The open conversation's row stays selected while another page covers it: only the one being
    // looked at has no unread result.
    void aSelectedConversationBehindAPageHasItsResult() {
        const auto entries = [](const QVariantMap& more) {
            QVariantMap row = more;
            row.insert("seen", false);
            row.insert("selected", true);
            return project(sourceOf({repository("/work/shop", {conversation("s1", "Done", row)})}),
                           {}, Memory())
                .size();
        };
        QCOMPARE(entries({{"viewed", false}}), 1);
        QCOMPARE(entries({{"viewed", true}}), 0);
        QCOMPARE(entries({}), 0);
    }

    // At one commit, a reading that could not be verified again does not replace one that was.
    void aStaleReadingOfTheSameCommitYields() {
        const SidebarTeam folder{
            .id = "7", .name = "Checkout", .members = {conversation("dev1", "Dev 1")}};
        auto recorded = pullRequest(4, "abc", {"T-2"});
        recorded.ci = WorkspacePullRequest::Ci::Failed;
        recorded.readAt = 1000;
        auto partial = recorded;
        partial.tasks.clear();
        partial.readAt = 2000;
        const auto entries = project(sourceOf({repository("/work/shop", {}, {folder})},
                                              {team("7", {task("T-2", "dev1", "4")})}),
                                     {{.teamId = "7", .rows = {recorded}},
                                      {.checkout = "/work/shop", .rows = {partial}, .stale = true}},
                                     Memory());
        QCOMPARE(entries.size(), 1);
        QVERIFY(!entries.constFirst().primary().stale);
    }

    // Several tasks name #5, but not all of them say whose they are: nobody is guessed.
    void aPartlyKnownLinkIsPickedInItsTeam_data() {
        QTest::addColumn<QString>("otherOwner");
        QTest::addColumn<bool>("otherListed");
        QTest::addColumn<QString>("key");
        const QString choose = QStringLiteral("local/pull/acme/shop#5");
        QTest::newRow("same-owner") << "dev1" << true << "local/dev1";
        QTest::newRow("other-owner") << "dev2" << true << choose;
        QTest::newRow("no-owner") << "" << true << choose;
        QTest::newRow("not-in-the-team") << "dev1" << false << choose;
    }

    void aPartlyKnownLinkIsPickedInItsTeam() {
        QFETCH(QString, otherOwner);
        QFETCH(bool, otherListed);
        QFETCH(QString, key);
        const SidebarTeam folder{
            .id = "7",
            .name = "Checkout",
            .members = {conversation("dev1", "Dev 1"), conversation("dev2", "Dev 2")}};
        QJsonArray tasks{task("T-3", "dev1", "5")};
        if (otherListed)
            tasks.append(task("T-4", otherOwner, "5"));
        auto request = pullRequest(5, "abc", {"T-3", "T-4"});
        request.ci = WorkspacePullRequest::Ci::Failed;
        const auto entries =
            project(sourceOf({repository("/work/shop", {}, {folder})}, {team("7", tasks)}),
                    {{.teamId = "7", .rows = {request}}}, Memory());
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries.constFirst().key, key);
        QCOMPARE(entries.constFirst().teamId, QStringLiteral("7"));
        QCOMPARE(entries.constFirst().primary().teamId, QStringLiteral("7"));
    }

    // Dismissing puts away that failure only: the next failed turn or job is another one.
    void dismissingIsForOneFailure() {
        const auto row = [](const qint64 at, const QString& job) {
            return conversation("s1", "Fails",
                                {{"status", "Error: no access"},
                                 {"lastTurnStartedAt", at},
                                 {"failedJobs", QVariantList{failedJob(job, "Run tests", 9000)}}});
        };
        Memory memory;
        auto entries =
            project(sourceOf({repository("/work/shop", {row(1000, "job-1")})}), {}, memory);
        QCOMPARE(entries.constFirst().facts.size(), 2);
        for (const Fact& fact : entries.constFirst().facts) {
            QVERIFY(fact.dismissible);
            QVERIFY(memory.dismiss(entries.constFirst().key + u'/' + fact.id));
        }
        QCOMPARE(
            project(sourceOf({repository("/work/shop", {row(1000, "job-1")})}), {}, memory).size(),
            0);
        QCOMPARE(project(sourceOf({repository("/work/shop", {row(2000, "job-1")})}), {}, memory)
                     .constFirst()
                     .primary()
                     .kind,
                 Kind::Error);
        QCOMPARE(project(sourceOf({repository("/work/shop", {row(1000, "job-2")})}), {}, Memory())
                     .constFirst()
                     .primary()
                     .reference,
                 QStringLiteral("job-2"));
    }

    void jobsFromBeforeAttentionAreHistory() {
        const auto row = conversation(
            "s1", "Idle", {{"failedJobs", QVariantList{failedJob("job-1", "Old", 400)}}});
        QCOMPARE(project(sourceOf({repository("/work/shop", {row})}), {}, Memory()).size(), 0);
    }

    void onlyTeamsWithPullRequestsAndRecentCheckoutsAreFollowed() {
        const SidebarTeam folder{
            .id = "7", .name = "Checkout", .members = {conversation("dev1", "Dev 1")}};
        SidebarTeam quiet = folder;
        quiet.id = "8";
        quiet.members.clear();
        QVariantList conversations;
        for (int index = 0; index < 40; ++index)
            conversations.append(
                conversation(QStringLiteral("s%1").arg(index), "Row",
                             {{"executionPath", QStringLiteral("/w/%1").arg(index)},
                              {"lastTurnStartedAt", index}}));
        const auto scopes = followedScopes(
            sourceOf({repository("/work/shop", conversations, {folder, quiet})},
                     {team("7", {task("T-2", "dev1", "4")}), team("8", {task("T-1", "dev1")})}));
        QCOMPARE(scopes.size(), 13);
        QCOMPARE(scopes.constFirst().kind, QStringLiteral("team"));
        QCOMPARE(scopes.constFirst().id, QStringLiteral("7"));
        QCOMPARE(scopes.at(1).checkout, QStringLiteral("/w/39"));
    }

  private:
    std::unique_ptr<QTemporaryDir> directory_;
};

QTEST_MAIN(AttentionModelTest)
#include "AttentionModelTest.moc"
