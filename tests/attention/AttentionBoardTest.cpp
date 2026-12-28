// SPDX-License-Identifier: MPL-2.0
// The app's one Attention list over windows and machines, and the pull request reads it asks for.
#include "attention/AttentionBoard.h"
#include "AttentionFixtures.h"
#include "attention/AttentionPullRequests.h"

#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace faifocode;
using namespace faifocode::attention;
using namespace faifocode::attention::fixtures;

namespace {

Source machine(const QString& id, const QString& title, const bool asks = true) {
    return {.machineId = id,
            .machineName = id == "local" ? "This Mac" : id,
            .repositories = {
                repository("/work/shop", {conversation("s1", title, {{"needsInput", asks}})})}};
}

QJsonObject row(const int number, const QString& head, const QString& ci) {
    return {{"repository", "Acme/Shop"},
            {"number", number},
            {"title", "Change"},
            {"url", QStringLiteral("https://github.com/Acme/Shop/pull/%1").arg(number)},
            {"state", "open"},
            {"head_commit", head.repeated(40)},
            {"ci", ci}};
}

QJsonObject reply(const QString& freshness, const QJsonArray& rows) {
    return {{"ok", true}, {"freshness", freshness}, {"rows", rows}};
}

// What waits in the fixture's repository on one machine.
qsizetype waitingOn(const Board& board, const QString& machineId) {
    const auto entries = board.entries();
    return std::count_if(entries.cbegin(), entries.cend(), [&machineId](const Entry& entry) {
        return entry.machineId == machineId && entry.repository == "/work/shop";
    });
}

} // namespace

class AttentionBoardTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        directory_ = std::make_unique<QTemporaryDir>();
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory_->path());
    }

    void twoWindowsOfOneMachineCountOnce() {
        Board board;
        QSignalSpy changed(&board, &Board::changed);
        QObject first;
        QObject second;
        board.publish(&first, machine("local", "Asks"), {});
        QCOMPARE(changed.size(), 1);
        board.publish(&second, machine("local", "Asks"), {});
        board.publish(&first, machine("local", "Asks"), {});
        QCOMPARE(changed.size(), 1);
        QCOMPARE(board.total().total(), 1);
        QCOMPARE(waitingOn(board, "local"), 1);
        board.forget(&first);
        QCOMPARE(board.total().total(), 1);
        board.forget(&second);
        QCOMPARE(board.total().total(), 0);
        QVERIFY(board.machines().isEmpty());
    }

    // The same path and session on two machines: two entries, and each its own entry.
    void machinesKeepTheirOwnCounts() {
        Board board;
        QObject window;
        QObject linux;
        board.publish(&window, machine("local", "Here"), {});
        board.publish(&linux, machine("kv", "There"), {});
        QCOMPARE(board.total().needsReply, 2);
        QCOMPARE(waitingOn(board, "local"), 1);
        QCOMPARE(waitingOn(board, "kv"), 1);
        board.publish(&linux, machine("kv", "There", false), {});
        QCOMPARE(waitingOn(board, "kv"), 0);
        QCOMPARE(waitingOn(board, "local"), 1);
    }

    // Offline keeps the last verified entries and says when; the connection replaces them.
    void aReconnectReplacesTheLastKnownEntries() {
        Board board;
        QObject window;
        QObject other;
        board.publish(&window, machine("kv", "Asks"), {});
        board.setOffline(&other, "kv");
        QVERIFY(board.isOnline("kv"));
        board.setOffline(&window, "kv");
        QVERIFY(!board.isOnline("kv"));
        QVERIFY(board.machines().constFirst().verifiedAt.isValid());
        QCOMPARE(board.entries().size(), 1);
        board.publish(&window, machine("kv", "Asks"), {});
        QVERIFY(board.isOnline("kv"));
        QCOMPARE(board.entries().size(), 1);
        board.publish(&window, machine("kv", "Asks", false), {});
        QVERIFY(board.entries().isEmpty());
    }

    // Opening goes to the window asked from when it shows the machine, and changes nothing that
    // still waits.
    void openingLeavesWhatWaits() {
        Board board;
        QObject first;
        QObject second;
        QList<QPair<QString, QString>> opened;
        const auto opener = [&opened](const QString& name) {
            return [&opened, name](const Board::Destination& destination) {
                opened.append({name, destination.sessionId});
            };
        };
        board.publish(&first, machine("local", "Asks"), opener("first"));
        board.publish(&second, machine("local", "Asks"), opener("second"));
        QVERIFY(board.open("local/s1", "question", {}, &first));
        QCOMPARE(opened, (QList<QPair<QString, QString>>{{"first", "s1"}}));
        QCOMPARE(board.total().needsReply, 1);
        QVERIFY(!board.open("local/gone", "question"));
    }

    void onlyAFailureCanBeDismissed() {
        Board board;
        QObject window;
        Source source = machine("local", "Fails");
        source.repositories[0].conversations = {
            conversation("s1", "Fails", {{"status", "Error: x"}, {"lastTurnStartedAt", 7}}),
            conversation("s2", "Asks", {{"needsInput", true}})};
        board.publish(&window, source, {});
        board.dismiss("local/s2", {"question"});
        QCOMPARE(board.entries().size(), 2);
        board.dismiss("local/s1", {"error@7"});
        QCOMPARE(board.entries().size(), 1);
    }

    void aPullRequestIsReadSeldomAndLateAnswersAreDropped() {
        PullRequestTracker tracker;
        qint64 now = 0;
        tracker.setClockForTesting([&now] { return now; });
        QList<PullRequestTracker::Reply> asked;
        tracker.setCall([&asked](const QString&, const QString&, PullRequestTracker::Reply answer) {
            asked.append(std::move(answer));
        });
        const FollowedScope scope{"checkout:/w", "conversation", "s1", "/w"};
        tracker.follow({scope});
        QCOMPARE(asked.size(), 0);
        tracker.setReady(true);
        QCOMPARE(asked.size(), 1);
        tracker.step();
        QCOMPARE(asked.size(), 1);

        // The daemon says the branch moved while the first read was on its way.
        tracker.noteChanged("conversation", "s1");
        QCOMPARE(asked.size(), 2);
        asked.at(1)(reply("current", {row(4, "b", "passed")}), {});
        asked.at(0)(reply("current", {row(4, "a", "failed")}), {});
        QCOMPARE(tracker.scopes().constFirst().rows.constFirst().head,
                 QStringLiteral("b").repeated(40));

        now += PullRequestTracker::kCheckoutMs - 1;
        tracker.step();
        QCOMPARE(asked.size(), 2);
        now += 1;
        tracker.step();
        QCOMPARE(asked.size(), 3);

        // A failed read keeps the last verified rows, marked.
        asked.at(2)({}, "offline");
        QCOMPARE(tracker.scopes().constFirst().rows.size(), 1);
        QVERIFY(tracker.scopes().constFirst().stale);
        tracker.setReady(false);
        tracker.setReady(true);
        QCOMPARE(asked.size(), 4);
        asked.at(3)(reply("current", {}), {});
        QVERIFY(tracker.scopes().isEmpty());
    }

    void anUnfollowedScopeLeaves() {
        PullRequestTracker tracker;
        PullRequestTracker::Reply answer;
        tracker.setCall([&answer](const QString&, const QString&, PullRequestTracker::Reply next) {
            answer = std::move(next);
        });
        tracker.setReady(true);
        tracker.follow({{"team:7", "team", "7", {}}});
        QVERIFY(answer);
        answer(reply("current", {row(4, "a", "failed")}), {});
        QCOMPARE(tracker.scopes().constFirst().teamId, QStringLiteral("7"));
        QSignalSpy changed(&tracker, &PullRequestTracker::changed);
        tracker.follow({});
        QCOMPARE(changed.size(), 1);
        QVERIFY(tracker.scopes().isEmpty());
        answer(reply("current", {row(4, "a", "failed")}), {});
        QVERIFY(tracker.scopes().isEmpty());
    }

  private:
    std::unique_ptr<QTemporaryDir> directory_;
};

QTEST_MAIN(AttentionBoardTest)
#include "AttentionBoardTest.moc"
