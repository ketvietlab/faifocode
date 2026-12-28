// ADR 0140: a team's side of the folders each task has of its own: when they are made, who is
// told, and what the leader's cleanup asks of the computer and answers. The coordinator runs on
// a real journal; the computer is a fake. The checks themselves are in TaskPlaceTest.cpp.
#include "TeamFakeHost.h"
#include "storage/LocalJournal.h"
#include "teams/TeamWorkplaces.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace faifocode::daemon;
using namespace team_test;

namespace {

const QString mergeCommit(40, QLatin1Char('a'));

class PlacesHost final : public FakeHost {
  public:
    places::Made makeTaskPlaces(const QString& repository, const QString& name,
                                const QString& marker) override {
        makes.append({repository, name, marker});
        places::Made made;
        if (!makeError.isEmpty()) {
            made.error = makeError;
            return made;
        }
        made.path = QDir(root).filePath(name);
        made.logs = made.path + QStringLiteral("-logs");
        (void)QDir().mkpath(made.path);
        (void)QDir().mkpath(made.logs);
        made.pathIdentity = placeIdentity(made.path);
        made.logsIdentity = placeIdentity(made.logs);
        made.marker = marker.isEmpty() ? QStringLiteral("marker-%1").arg(makes.size()) : marker;
        return made;
    }
    places::Identity placeIdentity(const QString& path) const override {
        return {.volume = volume, .file = QStringLiteral("file of ") + path};
    }
    bool isTaskPlace(const QString& path, const places::Identity& identity,
                     const QString& marker) const override {
        const QFileInfo there(path);
        return there.isDir() && !there.isSymLink() && identity == placeIdentity(path) &&
               !marker.isEmpty();
    }
    void askRemovePlaces(const places::Request& request, places::Removed done) override {
        requests.append(request);
        QList<places::Outcome> outcomes;
        for (const places::Place& place : request.places)
            outcomes.append(answers.value(place.id, {.id = place.id, .removed = true}));
        if (holdRemoval)
            waiting = [done, outcomes] { done(outcomes); };
        else
            done(outcomes);
    }
    void askFreeSpace(const QStringList& paths, const bool simulators,
                      places::FreeSpace done) override {
        spaceAsks.append({paths, simulators});
        done({{QStringLiteral("/"), free += 1000}});
    }

    struct Make final {
        QString repository;
        QString name;
        QString marker;
    };
    QString root;
    QString volume = QStringLiteral("disk-1");
    QString makeError;
    QList<Make> makes;
    QList<places::Request> requests;
    QHash<QString, places::Outcome> answers;
    QList<std::pair<QStringList, bool>> spaceAsks;
    qint64 free{0};
    bool holdRemoval{false};
    std::function<void()> waiting;
};

} // namespace

class TeamTaskPlacesTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    std::unique_ptr<QTemporaryDir> disk_;
    std::unique_ptr<PlacesHost> host_;
    std::unique_ptr<LocalJournal> journal_;
    std::unique_ptr<TeamCoordinator> teams_;
    qint64 team_{0};
    int number_{0};

    const Team& team() { return *teams_->team(team_); }
    const Task& get(const QString& id) { return *team().task(id); }
    void start() {
        teams_ = std::make_unique<TeamCoordinator>(journal_.get(), host_.get());
        teams_->setQuietPeriod(60 * 60 * 1000);
        teams_->setPullRequestPeriod(60 * 60 * 1000, 0);
        teams_->load();
    }
    QString assigned(const QString& title = QStringLiteral("Cart")) {
        QString id;
        [&] {
            QVERIFY(teams_->createTask(team_, {.title = title, .lane = "Web"}, "lead", &id).ok());
            QVERIFY(teams_->assignTask(team_, id, "dev1", "lead").ok());
        }();
        return id;
    }
    void toReview(const QString& id) {
        [&] {
            QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
            QVERIFY(QDir().mkpath(get(id).worktree));
            QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        }();
    }
    void merge(const QString& id) {
        toReview(id);
        [&] {
            const QString url = QStringLiteral("https://github.com/o/r/pull/%1").arg(++number_);
            QVERIFY(teams_->updateTask(team_, id, {{"pull_request", url}}, "lead").ok());
            finishReview(*teams_, "rev", "Verdict: no findings", true);
            QCOMPARE(get(id).state, state::ready);
            const Task& task = get(id);
            host_->pullRequests.insert(
                url,
                {.state = QStringLiteral("merged"),
                 .mergeCommit = mergeCommit,
                 .error = {},
                 .headCommit = task.headCommit,
                 .headBranch = task.branch,
                 .baseBranch = taskScope(team(), task).integrationBranch,
                 .url = url,
                 .repositoryId = host_->completionRepository(team(), task).value_or(QString{})});
            teams_->checkPullRequests(team_);
            QCOMPARE(get(id).state, state::done);
        }();
    }
    void report(const QString& id, const QJsonArray& list) {
        const TeamResult result = teams_->reportPlaces(team_, id, {{"places", list}}, "dev1");
        QVERIFY2(result.ok(), result.ok() ? "" : qPrintable(result.error->message));
    }
    QJsonObject clean(const QStringList& ids = {}) {
        auto answer = std::make_shared<QJsonObject>();
        teams_->cleanupMerged(
            team_, ids, ids.isEmpty(), "lead",
            [answer](const std::optional<TeamError>& error, const QJsonObject& cleanup) {
                *answer = error ? QJsonObject{{"error", error->code}} : cleanup;
            });
        (void)QTest::qWaitFor([&] { return !answer->isEmpty(); }, 10'000);
        return *answer;
    }
    // The task's row in the answer, whichever list it is in.
    static QJsonObject rowOf(const QJsonObject& answer, const QString& id) {
        for (const QString& list : {"removed", "kept", "refused", "pending"})
            for (const QJsonValue& row : answer.value(list).toArray())
                if (row[QStringLiteral("task_id")].toString() == id)
                    return row.toObject();
        return {};
    }
    static QJsonObject placeIn(const QJsonObject& row, const QString& id) {
        for (const QJsonValue& place : row.value("places").toArray())
            if (place[QStringLiteral("id")].toString() == id)
                return place.toObject();
        return {};
    }
    QJsonObject placeOf(const QString& task, const QString& kind) {
        for (const QJsonValue& place : get(task).workplaces)
            if (place[QStringLiteral("kind")].toString() == kind)
                return place.toObject();
        return {};
    }
    QString lastBody(const QString& kind) {
        const QList<TeamMessage> found = host_->of(kind);
        return found.isEmpty() ? QString{} : found.constLast().body;
    }

  private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        teams_.reset();
        journal_.reset();
        QFile::remove(directory_.filePath("journal.sqlite3"));
        disk_ = std::make_unique<QTemporaryDir>();
        host_ = std::make_unique<PlacesHost>();
        host_->root = disk_->filePath("tasks");
        host_->worktreeRoot = disk_->filePath("wt-");
        number_ = 0;
        for (const QString& id : {"lead", "dev1", "dev2", "dev3"})
            host_->add(id);
        host_->add("rev", "claude");
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        start();
        team_ = teams_->create(standardTeam(), "user").teamId;
        QVERIFY(team_ > 0);
    }

    // ---- Made -----------------------------------------------------------------------------

    void aTaskHasItsFoldersWhenItIsAssigned() {
        const QString id = assigned();
        QCOMPARE(host_->makes.size(), 1);
        const QString name = QStringLiteral("%1-team%2-t1").arg(journal_->daemonLabel()).arg(team_);
        QCOMPARE(host_->makes.first().name, name);
        QCOMPARE(host_->makes.first().repository, team().repository);
        const QJsonObject temp = placeOf(id, "temp");
        const QJsonObject log = placeOf(id, "log");
        QCOMPARE(temp["path"].toString(), QDir(host_->root).filePath(name));
        QCOMPARE(log["path"].toString(), temp["path"].toString() + "-logs");
        for (const QJsonObject& place : {temp, log}) {
            QCOMPARE(place["machine"].toString(), QStringLiteral("local"));
            QCOMPARE(place["reported_by"].toString(), QStringLiteral("daemon"));
            const QJsonObject record =
                get(id).workplaceRecords.value(place["id"].toString()).toObject();
            QCOMPARE(record["marker"].toString(), QStringLiteral("marker-1"));
            QCOMPARE(record["volume"].toString(), QStringLiteral("disk-1"));
        }
        const QString body = lastBody("assignment");
        QVERIFY2(body.contains("Temporary folder: " + temp["path"].toString()), qPrintable(body));
        QVERIFY(body.contains("Log folder: " + log["path"].toString()));
        QVERIFY(body.contains(name + "-"));
        // Kept across a restart, and not made again.
        start();
        QCOMPARE(placeOf(id, "temp"), temp);
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QCOMPARE(host_->makes.size(), 1);
    }

    void theReviewerIsToldToo() {
        const QString id = assigned();
        toReview(id);
        const QString body = lastBody("review");
        QVERIFY2(body.contains("Temporary folder: " + placeOf(id, "temp")["path"].toString()),
                 qPrintable(body));
    }

    void aTaskGoesOnWithoutFolders() {
        host_->makeError = QStringLiteral("/work is inside the repository /.");
        const QString id = assigned();
        QVERIFY(!get(id).worktree.isEmpty());
        QVERIFY(placeOf(id, "temp").isEmpty());
        QVERIFY2(lastBody("assignment").contains("Temporary folder: none. " + host_->makeError),
                 qPrintable(lastBody("assignment")));
        const auto notes = [&] {
            int count = 0;
            for (const HistoryEntry& entry : get(id).history)
                count += entry.text.contains(host_->makeError) ? 1 : 0;
            return count;
        };
        QCOMPARE(notes(), 1);
        // The same answer again is not news.
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QCOMPARE(notes(), 1);
        // A task from before the folders, or one that could not have them, gets them later.
        host_->makeError.clear();
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        QVERIFY(!placeOf(id, "temp").isEmpty());
        const QString body = lastBody("review");
        QVERIFY2(body.contains("Temporary folder: " + placeOf(id, "temp")["path"].toString()),
                 qPrintable(body));
    }

    void theLabelIsMadeOnce() {
        const QString label = journal_->daemonLabel();
        QCOMPARE(label.size(), 6);
        for (const QChar letter : label)
            QVERIFY(letter.isDigit() || letter.isLower());
        journal_ = std::make_unique<LocalJournal>(directory_.filePath("journal.sqlite3"));
        QCOMPARE(journal_->daemonLabel(), label);
        LocalJournal other(directory_.filePath("other.sqlite3"));
        QVERIFY(other.daemonLabel() != label);
        teams_.reset();
    }

    // ---- Written to -----------------------------------------------------------------------

    void onlyItsMembersWriteThereAndOnlyFromItsWorktree() {
        const QString id = assigned();
        toReview(id);
        const QString other = assigned("Second");
        QVERIFY(QDir().mkpath(get(other).worktree));
        const auto real = [](const QJsonObject& place) {
            return QFileInfo(place["path"].toString()).canonicalFilePath();
        };
        const QStringList both{real(placeOf(id, "temp")), real(placeOf(id, "log"))};
        QCOMPARE(teams_->writablePlaces("dev1", get(id).worktree), both);
        // Each turn gets those of the task it works on, not those of the member's other tasks.
        QCOMPARE(teams_->writablePlaces("dev1", get(other).worktree).size(), 2);
        QVERIFY(teams_->writablePlaces("dev1", get(other).worktree) != both);
        QCOMPARE(teams_->writablePlaces("dev2", get(id).worktree), QStringList());
        QCOMPARE(teams_->writablePlaces("dev1", disk_->path()), QStringList());
        QCOMPARE(teams_->writablePlaces("dev1", {}), QStringList());
        QCOMPARE(teams_->writablePlaces("nobody", get(id).worktree), QStringList());
    }

    // A link put in place of a folder would open what it points to.
    void aReplacedFolderIsNotWrittenTo() {
        const QString id = assigned();
        QVERIFY(QDir().mkpath(get(id).worktree));
        const QString temp = placeOf(id, "temp")["path"].toString();
        const QString log = placeOf(id, "log")["path"].toString();
        const QString private_ = disk_->filePath("private");
        QVERIFY(QDir().mkpath(private_));
        const auto writable = [&] { return teams_->writablePlaces("dev1", get(id).worktree); };
        QCOMPARE(writable().size(), 2);
        QVERIFY(QDir().rename(temp, disk_->filePath("aside")));
        QVERIFY(QFile::link(private_, temp));
        QCOMPARE(writable(), QStringList{QFileInfo(log).canonicalFilePath()});
        // It is made again; when that cannot be, the members are told and not sent there.
        host_->makeError = temp + QStringLiteral(" is not a folder.");
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QCOMPARE(host_->makes.size(), 2);
        QVERIFY(teams_->moveTask(team_, id, state::inReview, "dev1").ok());
        const QString body = lastBody("review");
        QVERIFY2(body.contains("Temporary folder: none. " + host_->makeError), qPrintable(body));
        QVERIFY(!body.contains("Temporary folder: " + temp));
        QCOMPARE(writable(), QStringList{QFileInfo(log).canonicalFilePath()});
        // The log folder is watched as well.
        QVERIFY(QFile::remove(temp));
        QVERIFY(QDir().rename(disk_->filePath("aside"), temp));
        QCOMPARE(writable().size(), 2);
        QVERIFY(QDir(log).removeRecursively());
        QVERIFY(QFile::link(private_, log));
        QCOMPARE(writable(), QStringList{QFileInfo(temp).canonicalFilePath()});
    }

    // ---- Cleaned --------------------------------------------------------------------------

    void theCallCleansWhatWasReportedHere() {
        const QString id = assigned();
        const QString udid = QStringLiteral("0F2B9C1E-1111-2222-3333-0123456789AB");
        report(id, {QJsonObject{{"path", "/build/x"}, {"kind", "build"}},
                    QJsonObject{{"path", udid}, {"kind", "simulator"}},
                    QJsonObject{{"path", "/cache/all"}, {"kind", "cache"}, {"shared", true}},
                    QJsonObject{{"machine", "builder"}, {"path", "/work/x"}, {"kind", "build"}}});
        const QString open = assigned("Open");
        merge(id);
        host_->answers.insert(
            "W-4", {.id = "W-4", .removed = false, .reason = "In use by make (PID 12)."});
        const QJsonObject answer = clean({id});
        const QJsonObject row = rowOf(answer, id);
        QVERIFY2(!row.isEmpty(), qPrintable(QJsonDocument(answer).toJson()));
        QCOMPARE(host_->requests.size(), 1);
        const places::Request asked = host_->requests.first();
        QCOMPARE(asked.repository, team().repository);
        QCOMPARE(asked.name, host_->makes.first().name);
        QCOMPARE(asked.mergedHead, get(id).headCommit);
        QCOMPARE(asked.inUse.value(get(open).worktree), open);
        QCOMPARE(asked.inUse.value(placeOf(open, "temp")["path"].toString()), open);
        QVERIFY(!asked.inUse.contains(get(id).worktree));
        QStringList ids;
        for (const places::Place& place : asked.places) {
            ids.append(place.id);
            QCOMPARE(place.trash.isEmpty(), place.kind == "simulator");
            QCOMPARE(place.keepUntilMs > QDateTime::currentMSecsSinceEpoch(), place.kind == "log");
        }
        // W-1 is the worktree. The shared cache and the other machine are not asked about.
        QCOMPARE(ids, (QStringList{"W-2", "W-3", "W-4", "W-5"}));
        QCOMPARE(placeIn(row, "W-2")["state"].toString(), QStringLiteral("removed"));
        QCOMPARE(placeIn(row, "W-5")["state"].toString(), QStringLiteral("removed"));
        for (const auto& [place, reason] :
             {std::pair{"W-4", "PID 12"}, {"W-6", "shared"}, {"W-7", "builder"}}) {
            QCOMPARE(placeIn(row, place)["state"].toString(), QStringLiteral("kept"));
            QVERIFY(placeIn(row, place)["reason"].toString().contains(reason));
            QVERIFY(!placeIn(row, place)["next"].toString().isEmpty());
        }
        // The board says the same.
        const auto state = [&](const int index) {
            return get(id)
                .workplaces.at(index)[QStringLiteral("cleanup")][QStringLiteral("state")]
                .toString();
        };
        QCOMPARE(state(1), QStringLiteral("removed"));
        QCOMPARE(state(3), QStringLiteral("kept"));
        QVERIFY(state(6).isEmpty());
        // Free space of the disk, before and after; no sum of folder sizes.
        QCOMPARE(host_->spaceAsks.size(), 2);
        QVERIFY(host_->spaceAsks.first().second);
        const QJsonObject space = answer["space"].toArray().first().toObject();
        QVERIFY2(!space.isEmpty(), qPrintable(QJsonDocument(answer).toJson()));
        QVERIFY(space["free_bytes_after"].toInteger() > space["free_bytes_before"].toInteger());
        // Again: only what is left.
        host_->answers.clear();
        const QJsonObject again = rowOf(clean({id}), id);
        QCOMPARE(host_->requests.size(), 2);
        QCOMPARE(host_->requests.last().places.size(), 1);
        QCOMPARE(placeIn(again, "W-4")["state"].toString(), QStringLiteral("removed"));
        QVERIFY(!placeIn(again, "W-7").isEmpty());
    }

    // The computer is told what others use: it finds it in the folders it is to remove.
    void whatOthersUseIsNamed() {
        const QString used = QStringLiteral("0F2B9C1E-1111-2222-3333-0123456789AB");
        const QString shared = QStringLiteral("0F2B9C1E-4444-2222-3333-0123456789AB");
        const QString id = assigned();
        const QString cache = placeOf(id, "temp")["path"].toString() + "/cache";
        report(id, {QJsonObject{{"path", used}, {"kind", "simulator"}},
                    QJsonObject{{"path", shared}, {"kind", "simulator"}},
                    QJsonObject{{"path", cache}, {"kind", "cache"}, {"shared", true}}});
        const QString open = assigned("Open");
        report(open, {QJsonObject{{"path", used.toLower()}, {"kind", "simulator"}},
                      QJsonObject{{"path", "/cache/open"}, {"kind", "cache"}, {"shared", true}}});
        // What a merged task reported as shared stays shared.
        const QString done = assigned("Done");
        report(done, {QJsonObject{{"path", shared}, {"kind", "simulator"}, {"shared", true}},
                      QJsonObject{{"path", "/cache/done"}, {"kind", "cache"}, {"shared", true}},
                      QJsonObject{{"path", "/build/done"}, {"kind", "build"}}});
        merge(done);
        merge(id);
        (void)clean({id});
        QCOMPARE(host_->requests.size(), 1);
        const places::Request asked = host_->requests.first();
        QCOMPARE(asked.shared.value(cache), QStringLiteral("W-6 of ") + id);
        QCOMPARE(asked.shared.value("/cache/open"), QStringLiteral("W-5 of ") + open);
        QCOMPARE(asked.shared.value("/cache/done"), QStringLiteral("W-5 of ") + done);
        QCOMPARE(asked.shared.size(), 3);
        QCOMPARE(asked.keptSimulators.size(), 2);
        QCOMPARE(asked.keptSimulators.value(used), open + " also uses it and is not done.");
        QVERIFY(asked.keptSimulators.value(shared).contains("reported as shared"));
        // Its own places are not in its way, nor what a merged task had for itself.
        QVERIFY(!asked.inUse.contains(placeOf(id, "temp")["path"].toString()));
        QVERIFY(!asked.inUse.contains("/build/done"));
    }

    // The worktree goes with everything in it, so it stays for the same reasons.
    void aWorktreeWithASharedPlaceStays() {
        const QString id = assigned();
        const QString cache = get(id).worktree + "/cache";
        report(id, {QJsonObject{{"path", cache}, {"kind", "cache"}, {"shared", true}}});
        merge(id);
        QVERIFY(QDir().mkpath(cache));
        const QJsonObject row = rowOf(clean({id}), id);
        QVERIFY2(row["reason"].toString().contains("reported as shared"),
                 QJsonDocument(row).toJson().constData());
        QVERIFY2(row["next"].toString().contains("shared false"),
                 QJsonDocument(row).toJson().constData());
        QVERIFY(QFileInfo(cache).isDir());
        // Once nobody uses it, it goes.
        report(id, {QJsonObject{{"path", cache}, {"kind", "cache"}, {"shared", false}}});
        (void)clean({id});
        QVERIFY(!QFileInfo::exists(cache));
    }

    void allMergedTakesWhatIsLeftHere() {
        const QString id = assigned();
        merge(id);
        host_->answers.insert(
            "W-3", {.id = "W-3", .removed = false, .reason = "Logs stay until 2027-01-07."});
        (void)clean();
        QCOMPARE(host_->requests.size(), 1);
        // The worktree is gone, the logs are not: the task is still in the list.
        QVERIFY(!rowOf(clean(), id).isEmpty());
        QCOMPARE(host_->requests.size(), 2);
        QCOMPARE(host_->requests.last().places.first().id, QStringLiteral("W-3"));
        host_->answers.clear();
        (void)clean();
        QCOMPARE(host_->requests.size(), 3);
        // With nothing left it is not.
        QVERIFY(rowOf(clean(), id).isEmpty());
        QCOMPARE(host_->requests.size(), 3);
    }

    // Reported when the worktree was gone already: nothing is removed, and the leader still hears
    // of them.
    void whatIsReportedLateIsListed() {
        const QString id = assigned();
        merge(id);
        (void)clean({id});
        QVERIFY(!QFileInfo::exists(get(id).worktree));
        QCOMPARE(host_->requests.size(), 1);
        QVERIFY(rowOf(clean({id}), id)["places"].toArray().isEmpty());
        report(id, {QJsonObject{{"path", "/cache/all"}, {"kind", "cache"}, {"shared", true}},
                    QJsonObject{{"machine", "builder"}, {"path", "/work/x"}, {"kind", "build"}}});
        const QJsonObject answer = clean({id});
        QCOMPARE(answer["removed"].toArray().size(), 1);
        const QJsonObject row = rowOf(answer, id);
        for (const auto& [place, reason] : {std::pair{"W-4", "shared"}, {"W-5", "builder"}}) {
            QVERIFY2(placeIn(row, place)["reason"].toString().contains(reason),
                     QJsonDocument(answer).toJson().constData());
            QVERIFY(!placeIn(row, place)["next"].toString().isEmpty());
        }
        // The leader has to do something about the other machine, so all of them include it.
        QVERIFY(!placeIn(rowOf(clean(), id), "W-5").isEmpty());
        const TeamResult cleaned = teams_->reportPlaces(
            team_, id, {{"cleaned", QJsonArray{QJsonObject{{"id", "W-5"}, {"state", "removed"}}}}},
            "lead");
        QVERIFY2(cleaned.ok(), cleaned.ok() ? "" : qPrintable(cleaned.error->message));
        QVERIFY(rowOf(clean(), id).isEmpty());
        const QJsonObject last = rowOf(clean({id}), id);
        QVERIFY(!placeIn(last, "W-4").isEmpty());
        QVERIFY(placeIn(last, "W-5").isEmpty());
        QCOMPARE(host_->requests.size(), 1);
    }

    // Nobody is told to remove on another machine what others use there.
    void whatOthersUseElsewhereIsNotToBeRemoved() {
        const auto on = [](const char* machine, const char* path, const bool shared = false) {
            return QJsonObject{
                {"machine", machine}, {"path", path}, {"kind", "cache"}, {"shared", shared}};
        };
        const QString id = assigned();
        report(id,
               {on("builder", "/cache/all", true), on("builder", "/work/a"),
                on("builder", "/work/b"), on("builder", "/work/c/build"), on("builder", "/work/d"),
                on("other", "/work/a"), on("builder", "/work/own/x"), on("windows", "D:\\Work\\e"),
                on("windows", "D:\\work\\f"), on("windows", "D:\\work\\\\g"),
                on("windows", "\\\\nas\\work\\h"), on("windows", "D:\\work\\i")});
        const QString open = assigned("Open");
        report(open, {on("builder", "/work/b"), on("builder", "/work/c"),
                      on("windows", "D:/work/g//cache"), on("windows", "\\\\nas/work//h")});
        const QString done = assigned("Done");
        report(done, {on("Builder", "/work/a/cache", true), on("builder", "/work/d"),
                      on("builder", "/work/own", true), on("windows", "d:/work/e/cache", true),
                      on("windows", "D:/work//f/cache", true), on("windows", "D:/work//i2", true)});
        merge(done);
        merge(id);
        const auto check = [&](const QList<std::pair<QString, QString>>& expected) {
            const QJsonObject row = rowOf(clean({id}), id);
            for (const auto& [place, reason] : expected) {
                const QJsonObject said = placeIn(row, place);
                const QByteArray json = QJsonDocument(said).toJson();
                QCOMPARE(said["state"].toString(), QStringLiteral("kept"));
                QVERIFY2(said["reason"].toString().contains(reason), json.constData());
                QVERIFY2(!said["next"].toString().isEmpty(), json.constData());
                QVERIFY2(said["next"].toString().contains("Remove exactly") ==
                             reason.startsWith("It is on"),
                         json.constData());
            }
        };
        const QString shared = QStringLiteral("reported as shared");
        const QString used = open + " also works there";
        // What a merged task had for itself, another machine's and a folder in a shared one are
        // not in the way.
        check({{"W-4", "Reported as shared"},
               {"W-5", shared},
               {"W-6", used},
               {"W-7", used},
               {"W-8", "It is on builder"},
               {"W-9", "It is on other"},
               {"W-10", "It is on builder"},
               {"W-11", shared},
               // A repeated separator names the same folder.
               {"W-12", shared},
               {"W-13", used},
               {"W-14", used},
               {"W-15", "It is on windows"}});
        // Nobody uses it any more.
        report(id, {on("builder", "/cache/all", false)});
        merge(open);
        check({{"W-4", "It is on builder"}, {"W-6", "It is on builder"}});
    }

    void theirCleanupDoesNotWaitForTheWorktrees() {
        const QString id = assigned();
        merge(id);
        host_->dirty.insert(get(id).worktree);
        host_->removalError = QStringLiteral("The worktree has uncommitted changes.");
        const QJsonObject row = rowOf(clean({id}), id);
        QCOMPARE(host_->requests.size(), 1);
        QCOMPARE(placeIn(row, "W-2")["state"].toString(), QStringLiteral("removed"));
        QVERIFY(QFileInfo::exists(get(id).worktree));
    }

    void onlyMergedWorkIsCleaned() {
        const QString id = assigned();
        QVERIFY(!rowOf(clean({id}), id).isEmpty());
        QVERIFY(host_->requests.isEmpty());
        QVERIFY(
            teams_->moveTask(team_, id, state::done, "user", "Closed by hand on purpose", {}, true)
                .ok());
        (void)clean({id});
        (void)clean();
        QVERIFY(host_->requests.isEmpty());
    }

    // The daemon stops while a folder is deleted: the next call goes on with the name it has.
    void aStoppedRemovalIsFoundAgain() {
        const QString id = assigned();
        merge(id);
        host_->holdRemoval = true;
        bool answered = false;
        teams_->cleanupMerged(
            team_, {id}, false, "lead",
            [&](const std::optional<TeamError>&, const QJsonObject&) { answered = true; });
        QTRY_COMPARE(host_->requests.size(), 1);
        const QString trash = host_->requests.first().places.first().trash;
        QVERIFY(trash.startsWith(".trash-"));
        QVERIFY(!host_->requests.first().places.first().resume);
        teams_.reset();
        host_->waiting = {};
        host_->holdRemoval = false;
        start();
        host_->answers.insert(
            "W-2",
            {.id = "W-2", .removed = false, .reason = "Part of it is left.", .unfinished = true});
        (void)clean({id});
        QCOMPARE(host_->requests.last().places.first().trash, trash);
        QVERIFY(host_->requests.last().places.first().resume);
        // Still not done, and known to the call after.
        host_->answers.clear();
        (void)clean({id});
        QCOMPARE(host_->requests.last().places.first().trash, trash);
        QVERIFY(host_->requests.last().places.first().resume);
        QVERIFY(!get(id).workplaceRecords.contains("W-2"));
    }

    // A folder somebody deleted is made again when the task goes on, with the marker its log
    // folder still has.
    // ADR 2026-12-28: a refresh takes a cleaned task off the board while its log still stays. The
    // cleanup finds it in the round, and what it reported as shared is still protected.
    void anArchivedTasksLogsAreStillCleaned() {
        const QString id = assigned();
        const QString shared = disk_->filePath("shared-cache");
        QVERIFY(QDir().mkpath(shared));
        report(id, {QJsonObject{{"path", shared}, {"kind", "build"}, {"shared", true}}});
        merge(id);
        const QString logs = placeOf(id, "log")["id"].toString();
        host_->answers.insert(logs, {.id = logs, .removed = false, .reason = "Logs stay until."});
        clean({id});
        // The merge cleanup may have taken it already. QDir("") is the current folder: never
        // remove that.
        if (const QString worktree = get(id).worktree; !worktree.isEmpty())
            QVERIFY(QDir(worktree).removeRecursively());
        QTRY_VERIFY(!teams_->removalsOpen());
        const auto refreshed = teams_->refresh(team_, team().revision, "user", false, {});
        QVERIFY2(refreshed.result.ok(),
                 refreshed.result.ok() ? "" : qPrintable(refreshed.result.error->message));
        QVERIFY(!team().task(id));
        QCOMPARE(journal_->teamRoundItemsWithPlaces().size(), 1);

        const QString other = assigned("Other");
        merge(other);
        host_->answers.clear();
        clean({other});
        QVERIFY(host_->requests.constLast().shared.contains(shared));

        // Its days are not over: a call for everything leaves it alone.
        const qsizetype asked = host_->requests.size();
        QVERIFY(rowOf(clean(), id).isEmpty());
        QCOMPARE(host_->requests.size(), asked);
        // Named, it is asked for with the day it may go.
        host_->answers.insert(logs, {.id = logs, .removed = false, .reason = "Logs stay until."});
        QCOMPARE(placeIn(rowOf(clean({id}), id), logs)["state"].toString(), QString("kept"));
        QCOMPARE(host_->requests.constLast().places.size(), 1);
        QVERIFY(host_->requests.constLast().places.first().keepUntilMs >
                QDateTime::currentMSecsSinceEpoch());

        // Once they are over, a call for everything takes it.
        auto item = *journal_->teamRoundItem(team_, "task", id);
        QJsonArray history = item.document["history"].toArray();
        const QString before =
            QDateTime::currentDateTimeUtc().addDays(-30).toString(Qt::ISODateWithMs);
        for (qsizetype index = 0; index < history.size(); ++index) {
            QJsonObject entry = history.at(index).toObject();
            entry.insert("at", before);
            history.replace(index, entry);
        }
        item.document.insert("history", history);
        QString error;
        QVERIFY(journal_->saveTeamRoundItem(item, &error));
        host_->answers.clear();
        QCOMPARE(placeIn(rowOf(clean(), id), logs)["state"].toString(), QString("removed"));
        const Task archived = teams_->archivedTask(team_, id)->first;
        for (const QJsonValue& place : archived.workplaces)
            if (place[QStringLiteral("id")].toString() == logs)
                QCOMPARE(place[QStringLiteral("cleanup")][QStringLiteral("state")].toString(),
                         QString("removed"));
        const qsizetype after = host_->requests.size();
        QVERIFY(rowOf(clean(), id).isEmpty());
        QCOMPARE(host_->requests.size(), after);
    }

    void aFolderThatIsGoneIsMadeAgain() {
        const QString id = assigned();
        const QJsonObject made = placeOf(id, "temp");
        const QString path = made["path"].toString();
        const auto places = get(id).workplaces.size();
        const QJsonObject record = get(id).workplaceRecords[made["id"].toString()].toObject();
        QVERIFY(QDir(path).removeRecursively());
        QVERIFY(teams_->moveTask(team_, id, state::inProgress, "dev1").ok());
        QCOMPARE(host_->makes.size(), 2);
        QCOMPARE(host_->makes.last().marker, record["marker"].toString());
        QVERIFY(!host_->makes.last().marker.isEmpty());
        QVERIFY(QFileInfo(path).isDir());
        QCOMPARE(get(id).workplaces.size(), places);
        QVERIFY(workplaces::isLeft(placeOf(id, "temp")));
    }
};

QTEST_GUILESS_MAIN(TeamTaskPlacesTest)
#include "TeamTaskPlacesTest.moc"
