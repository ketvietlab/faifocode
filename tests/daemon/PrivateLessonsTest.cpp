#include "memory/PrivateLessons.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTest>

using namespace faifocode::daemon::memory;

namespace {

const QByteArray approvedDigest(32, 'a');
const QByteArray changedDigest(32, 'z');

struct Fixture {
    QTemporaryDir directory;
    Scope scope{"owner-a", "machine-a", "project-a", "worktree-a", 1, 1, "chat-a", "account-a"};
    qint64 stamp{1'800'000'000};
    bool allow{true};
    bool clockKnown{true};
    QByteArray digest{approvedDigest};
    EvidenceState evidenceState{EvidenceState::Current};
    QString excerpt{"QCOMPARE(actual, expected);"};
    std::function<void()> duringExcerpt;
    std::unique_ptr<PrivateLessons> store;

    void open() {
        store = PrivateLessons::open(
            QFileInfo(directory.path()).canonicalFilePath(),
            {[this](const Scope& tested) { return allow && tested == scope; },
             [this]() -> std::optional<qint64> {
                 return clockKnown ? std::optional{stamp} : std::nullopt;
             },
             [this](const Scope&, const Source&, bool includeExcerpt) {
                 if (includeExcerpt && duringExcerpt)
                     duringExcerpt();
                 return Evidence{evidenceState, digest, includeExcerpt ? excerpt : QString{}};
             }});
    }

    void enable() {
        for (const auto level : {GrantLevel::Owner, GrantLevel::Machine, GrantLevel::Project,
                                 GrantLevel::Conversation}) {
            if (!store->grant(scope, level).enabled)
                QCOMPARE(store->setGrant(scope, level, 0, true), Status::Applied);
        }
    }

    Draft draft(QString summary = "Check the result code") const {
        return {summary,
                "Test correction",
                {"exit code", "Regression"},
                {"tests/Example.cpp", "suite::checksExit", 12, 2, approvedDigest},
                24};
    }

    Version approve(const QString& nonce, const Draft& draft) {
        const auto result = store->save(scope, nonce, draft);
        if (!result || store->approve(scope, result->version) != Status::Applied)
            return {};
        return result->version;
    }

    SearchResult search(const QString& turn) {
        SearchRequest request;
        request.terms = {"EXIT", "regression"};
        return store->search(scope, turn, request);
    }

    QString databasePath() const {
        return QDir(directory.path()).filePath("private-lessons/lessons.sqlite");
    }
};

class Inspector {
  public:
    explicit Inspector(const QString& path)
        : db(QSqlDatabase::addDatabase("QSQLITE", "inspector")) {
        db.setDatabaseName(path);
        db.open();
    }
    ~Inspector() {
        db.close();
        db = {};
        QSqlDatabase::removeDatabase("inspector");
    }

    QVariant read(const QString& sql) const {
        QSqlQuery query(db);
        return query.exec(sql) && query.next() ? query.value(0) : QVariant{};
    }

    bool execute(const QString& sql) const { return QSqlQuery(db).exec(sql); }

    QSqlDatabase db;
};
} // namespace

class PrivateLessonsTest final : public QObject {
    Q_OBJECT

  private slots:
    void startsOffAndRequiresExactReview();
    void scopesAndDestinationsDoNotJoin();
    void saveRetriesAreDestinationScoped();
    void rankingAndDuplication();
    void selectedSummariesRequireCurrentSearch();
    void ambiguousConflictingAndOverflow();
    void evidenceTimeAndPauseFence();
    void forgetInterruptsReadsAndResumesCleanup();
    void sourceDeletionRemovesDependentDraft();
    void sourceDeletionDuringRecallClearsStoredCopies();
    void refusesUnsafeStorage();
};

void PrivateLessonsTest::selectedSummariesRequireCurrentSearch() {
    Fixture f;
    f.open();
    f.enable();
    const auto version = f.approve("save", f.draft());
    QVERIFY(!version.id.isEmpty());
    QVERIFY(!f.store->selectSummaries(f.scope, "turn", {version}));
    QCOMPARE(f.search("turn").matches.size(), 1);
    const auto selected = f.store->selectSummaries(f.scope, "turn", {version, version});
    QVERIFY(selected);
    QCOMPARE(selected->size(), 1);
    QCOMPARE(selected->first().text, f.draft().summary);
    QCOMPARE(selected->first().source.path, f.draft().source.path);
    QVERIFY(!f.store->selectSummaries(f.scope, "next", {version}));
    QVERIFY(!f.store->selectSummaries(f.scope, "turn", {Version{"guessed", 1}}));
    QCOMPARE(f.store->revoke(f.scope, version), Status::Applied);
    QVERIFY(!f.store->selectSummaries(f.scope, "turn", {version}));
}

void PrivateLessonsTest::startsOffAndRequiresExactReview() {
    Fixture fixture;
    fixture.open();
    QVERIFY(fixture.store);
    QVERIFY(!fixture.store->save(fixture.scope, "save-1", fixture.draft()));
    QCOMPARE(fixture.store->setGrant(fixture.scope, GrantLevel::Owner, 0, true), Status::Applied);
    QVERIFY(!fixture.store->save(fixture.scope, "save-1", fixture.draft()));
    fixture.enable();
    const auto created = fixture.store->save(fixture.scope, "save-1", fixture.draft());
    QVERIFY(created);
    const auto retry = fixture.store->save(fixture.scope, "save-1", fixture.draft());
    QVERIFY(retry);
    QCOMPARE(retry->version.id, created->version.id);
    QVERIFY(!fixture.store->save(fixture.scope, "save-1", fixture.draft("Changed summary")));
    QCOMPARE(fixture.search("draft").status, SearchStatus::Empty);
    QCOMPARE(fixture.store->approve(fixture.scope, created->version), Status::Applied);
    const auto confirmed = fixture.store->preview(fixture.scope, created->version);
    QVERIFY(confirmed);
    QCOMPARE(confirmed->reviewDeadline, fixture.stamp + 30 * 24 * 60 * 60);
    ++fixture.stamp;
    QCOMPARE(fixture.store->approve(fixture.scope, created->version), Status::Applied);
    QCOMPARE(fixture.store->preview(fixture.scope, created->version)->reviewDeadline,
             confirmed->reviewDeadline);
    QCOMPARE(fixture.search("approved").matches.size(), 1);
    const auto edited = fixture.store->save(fixture.scope, "save-2",
                                            fixture.draft("New correction"), created->version);
    QVERIFY(edited);
    QCOMPARE(edited->version.id, created->version.id);
    QCOMPARE(edited->version.number, 2);
    QCOMPARE(fixture.search("edited").status, SearchStatus::Empty);
    QCOMPARE(fixture.store->approve(fixture.scope, created->version), Status::Unavailable);
    QCOMPARE(fixture.store->approve(fixture.scope, edited->version), Status::Applied);
    QCOMPARE(fixture.search("approved edit").matches.size(), 0); // Invalid turn identifier.
    const auto found = fixture.search("approved-edit");
    QCOMPARE(found.matches.size(), 1);
    QCOMPARE(found.matches.front().summary, "New correction");
}

void PrivateLessonsTest::scopesAndDestinationsDoNotJoin() {
    Fixture fixture;
    fixture.open();
    QVERIFY(fixture.store);
    fixture.enable();
    const Scope original = fixture.scope;
    const auto version = fixture.approve("save-1", fixture.draft());
    QVERIFY(!version.id.isEmpty());
    QCOMPARE(fixture.search("matched").matches.size(), 1);
    QCOMPARE(fixture.store->receipts(original, "matched").size(), 1);
    fixture.allow = false;
    QVERIFY(!fixture.store->preview(original, version));
    QVERIFY(fixture.store->read(original, "matched", version).isEmpty());
    fixture.allow = true;
    for (auto attribute :
         {&Scope::owner, &Scope::machine, &Scope::project, &Scope::conversation, &Scope::account}) {
        fixture.scope = original;
        fixture.scope.*attribute += "-other";
        fixture.enable();
        QVERIFY(fixture.store->list(fixture.scope).isEmpty());
        QVERIFY(!fixture.store->preview(fixture.scope, version));
        QVERIFY(fixture.store->receipts(fixture.scope, "matched").isEmpty());
        QVERIFY(fixture.store->read(fixture.scope, "matched", version).isEmpty());
        QCOMPARE(fixture.search("other").status, SearchStatus::Empty);
        QCOMPARE(fixture.store->forget(fixture.scope, version.id),
                 fixture.store->forget(fixture.scope, "absent"));
    }
    fixture.scope = original;
    fixture.scope.worktree = "worktree-b";
    ++fixture.scope.contextRevision;
    QVERIFY(fixture.store->receipts(fixture.scope, "matched").isEmpty());
    QVERIFY(fixture.store->read(fixture.scope, "matched", version).isEmpty());
    fixture.digest = changedDigest;
    QCOMPARE(fixture.search("different-worktree").status, SearchStatus::Empty);
}

void PrivateLessonsTest::saveRetriesAreDestinationScoped() {
    Fixture fixture;
    fixture.open();
    QVERIFY(fixture.store);
    fixture.enable();
    const Scope original = fixture.scope;
    QSet<QString> savedIds;
    for (const auto& conversation : {"chat-a", "chat-b"}) {
        for (const auto& account : {"account-a", "account-b"}) {
            fixture.scope.conversation = QString::fromLatin1(conversation);
            fixture.scope.account = QString::fromLatin1(account);
            fixture.enable();
            const auto created =
                fixture.store->save(fixture.scope, "shared-nonce", fixture.draft());
            QVERIFY(created);
            QVERIFY(!savedIds.contains(created->version.id));
            savedIds.insert(created->version.id);
            const auto retry = fixture.store->save(fixture.scope, "shared-nonce", fixture.draft());
            QVERIFY(retry);
            QCOMPARE(retry->version.id, created->version.id);
            if (fixture.scope == original) {
                QCOMPARE(fixture.store->forget(fixture.scope, created->version.id),
                         Status::Applied);
                QVERIFY(!fixture.store->save(fixture.scope, "shared-nonce", fixture.draft()));
            }
        }
    }
    QCOMPARE(savedIds.size(), 4);
}

void PrivateLessonsTest::rankingAndDuplication() {
    Fixture fixture;
    fixture.open();
    QVERIFY(fixture.store);
    fixture.enable();
    auto draft = fixture.draft();
    const auto matching = fixture.approve("save-1", draft);
    QVERIFY(!matching.id.isEmpty());
    draft.summary = "Inspect a different sample";
    draft.source.path = "tests/Different.cpp";
    draft.source.symbol = "suite::different";
    const auto ranked = fixture.approve("save-2", draft);
    QVERIFY(!ranked.id.isEmpty());
    draft.source.path = "tests/SameSummary.cpp";
    draft.source.lineCount = 1;
    draft.source.symbol = "suite::short";
    const auto duplicate = fixture.approve("save-3", draft);
    QVERIFY(!duplicate.id.isEmpty());
    draft.source.path = "tests/Third.cpp";
    draft.source.symbol = "suite::third";
    draft.summary = "Check the third sample";
    const auto tie = fixture.approve("save-4", draft);
    QVERIFY(!tie.id.isEmpty());

    SearchRequest selected;
    selected.paths = {"tests/Example.cpp"};
    selected.symbols = {"suite::checksExit"};
    selected.terms = {" EXIT ", "exit", "REGRESSION", "CODE"};
    const auto exact = fixture.store->search(fixture.scope, "exact", selected);
    QCOMPARE(exact.matches.size(), 1);
    QCOMPARE(exact.matches.front().score, 9);
    QCOMPARE(exact.matches.front().reasons, 7u);
    QCOMPARE(fixture.store->read(fixture.scope, "exact", matching), fixture.excerpt);
    QVERIFY(fixture.store->read(fixture.scope, "exact", matching).isEmpty());
    QCOMPARE(fixture.store->search(fixture.scope, "exact", selected).status, SearchStatus::Empty);
    selected = {};
    selected.terms = {"exit", "regression"};
    selected.delivered = {matching};
    const auto matches = fixture.store->search(fixture.scope, "dedup", selected).matches;
    QCOMPARE(matches.size(), 2);
    QCOMPARE(matches.front().version.id, std::min(tie.id, duplicate.id));
    QCOMPARE(matches.back().version.id, std::max(tie.id, duplicate.id));
    selected.existingSummaries = {draft.summary, "Inspect a different sample"};
    QCOMPARE(fixture.store->search(fixture.scope, "instructions", selected).status,
             SearchStatus::Empty);
    selected = {};
    selected.terms = {"exit", "EXIT", "unrelated"};
    QCOMPARE(fixture.store->search(fixture.scope, "single-term", selected).status,
             SearchStatus::Empty);
}

void PrivateLessonsTest::ambiguousConflictingAndOverflow() {
    Fixture fixture;
    fixture.open();
    QVERIFY(fixture.store);
    fixture.enable();
    auto draft = fixture.draft();
    QVERIFY(!fixture.approve("save-1", draft).id.isEmpty());
    draft.source.path = "tests/Second.cpp";
    QVERIFY(!fixture.approve("save-2", draft).id.isEmpty());
    SearchRequest selected;
    selected.symbols = {draft.source.symbol};
    QCOMPARE(fixture.store->search(fixture.scope, "ambiguous", selected).status,
             SearchStatus::Empty);
    selected.paths = {"tests/Unknown.cpp"};
    QCOMPARE(fixture.store->search(fixture.scope, "contradictory", selected).status,
             SearchStatus::Empty);
    draft.summary = "A conflicting correction";
    QVERIFY(!fixture.approve("save-3", draft).id.isEmpty());
    QCOMPARE(fixture.search("conflict").status, SearchStatus::Conflict);
    QCOMPARE(fixture.search("conflict-fenced").matches.size(), 1);

    for (int index = 0; index < 63; ++index) {
        draft.source.path = QString("tests/Case%1.cpp").arg(index);
        QVERIFY(!fixture.approve(QString("overflow-%1").arg(index), draft).id.isEmpty());
    }
    QCOMPARE(fixture.search("sixty-four").status, SearchStatus::Matches);
    draft.source.path = "tests/Last.cpp";
    draft.source.symbol = "suite::last";
    QVERIFY(!fixture.approve("overflow-last", draft).id.isEmpty());
    QCOMPARE(fixture.search("sixty-five").status, SearchStatus::Narrow);
    selected = {};
    selected.terms = {"exit", "regression"};
    selected.paths = {draft.source.path};
    const auto byPath = fixture.store->search(fixture.scope, "sixty-five", selected);
    QCOMPARE(byPath.matches.size(), 1);
    QCOMPARE(byPath.matches.front().score, 6);
    QCOMPARE(byPath.matches.front().path, draft.source.path);
    QCOMPARE(fixture.store->search(fixture.scope, "sixty-five", selected).status,
             SearchStatus::Empty);

    QCOMPARE(fixture.search("symbol-narrowing").status, SearchStatus::Narrow);
    selected.paths.clear();
    selected.symbols = {draft.source.symbol};
    const auto bySymbol = fixture.store->search(fixture.scope, "symbol-narrowing", selected);
    QCOMPARE(bySymbol.matches.size(), 1);
    QCOMPARE(bySymbol.matches.front().score, 5);
}

void PrivateLessonsTest::evidenceTimeAndPauseFence() {
    Fixture fixture;
    fixture.open();
    QVERIFY(fixture.store);
    fixture.enable();
    const auto version = fixture.approve("save-1", fixture.draft());
    QVERIFY(!version.id.isEmpty());
    QCOMPARE(fixture.search("before-pause").matches.size(), 1);
    QCOMPARE(fixture.store->setGrant(fixture.scope, GrantLevel::Project, 1, false),
             Status::Applied);
    QCOMPARE(fixture.store->setGrant(fixture.scope, GrantLevel::Project, 1, false),
             Status::Applied);
    QCOMPARE(fixture.store->setGrant(fixture.scope, GrantLevel::Project, 1, true), Status::Stale);
    QCOMPARE(fixture.search("paused").status, SearchStatus::Empty);
    QCOMPARE(fixture.store->setGrant(fixture.scope, GrantLevel::Project, 2, true), Status::Applied);
    QVERIFY(fixture.store->receipts(fixture.scope, "before-pause").isEmpty());
    QVERIFY(fixture.store->read(fixture.scope, "before-pause", version).isEmpty());
    QCOMPARE(fixture.search("resumed").matches.size(), 1);
    fixture.duringExcerpt = [&] { fixture.scope.account = "account-b"; };
    const Scope oldAccount = fixture.scope;
    QVERIFY(fixture.store->read(oldAccount, "resumed", version).isEmpty());
    fixture.scope = oldAccount;
    fixture.duringExcerpt = {};
    fixture.clockKnown = false;
    QCOMPARE(fixture.search("uncertain").status, SearchStatus::Empty);
    fixture.clockKnown = true;
    --fixture.stamp;
    fixture.store.reset();
    fixture.open();
    QVERIFY(fixture.store);
    QCOMPARE(fixture.search("clock-rollback").status, SearchStatus::Empty);
    ++fixture.stamp;
    fixture.evidenceState = EvidenceState::Conflict;
    QCOMPARE(fixture.search("evidence-conflict").status, SearchStatus::Conflict);
    fixture.evidenceState = EvidenceState::Current;
    QCOMPARE(fixture.search("restored-evidence").status, SearchStatus::Empty);
    const auto reviewed = fixture.store->save(fixture.scope, "save-2", fixture.draft(), version);
    QVERIFY(reviewed);
    QCOMPARE(fixture.store->approve(fixture.scope, reviewed->version), Status::Applied);
    fixture.stamp += 30 * 24 * 60 * 60;
    QCOMPARE(fixture.search("expired").status, SearchStatus::Empty);
    QCOMPARE(fixture.store->approve(fixture.scope, reviewed->version), Status::Stale);
}

void PrivateLessonsTest::forgetInterruptsReadsAndResumesCleanup() {
    Fixture fixture;
    fixture.open();
    QVERIFY(fixture.store);
    fixture.enable();
    const auto version = fixture.approve("save-1", fixture.draft());
    QVERIFY(!version.id.isEmpty());
    QCOMPARE(fixture.search("before-forget").matches.size(), 1);
    {
        Inspector sql(fixture.databasePath());
        QVERIFY(sql.execute("CREATE TRIGGER pause_cleanup BEFORE DELETE ON lessons "
                            "BEGIN SELECT RAISE(ABORT,'fixture interruption'); END"));
        fixture.duringExcerpt = [&] {
            QCOMPARE(fixture.store->forget(fixture.scope, version.id), Status::CleanupPending);
        };
        QVERIFY(fixture.store->read(fixture.scope, "before-forget", version).isEmpty());
        QVERIFY(!fixture.store->preview(fixture.scope, version));
        QVERIFY(fixture.store->receipts(fixture.scope, "before-forget").isEmpty());
        const auto pending = fixture.store->cleanupStatus(fixture.scope);
        QVERIFY(pending);
        QCOMPARE(pending->pending, 1);
        QCOMPARE(pending->completed, 0);
        QCOMPARE(sql.read("SELECT count(*) FROM versions").toInt(), 1);
        QVERIFY(sql.execute("DROP TRIGGER pause_cleanup"));
    }
    fixture.store.reset();
    fixture.open();
    QVERIFY(fixture.store);
    QVERIFY(!fixture.store->preview(fixture.scope, version));
    QCOMPARE(fixture.search("after-restart").status, SearchStatus::Empty);
    QVERIFY(!fixture.store->save(fixture.scope, "save-1", fixture.draft()));
    const auto cleanup = fixture.store->cleanupStatus(fixture.scope);
    QVERIFY(cleanup);
    QCOMPARE(cleanup->pending, 0);
    QCOMPARE(cleanup->completed, 1);
    {
        Inspector sql(fixture.databasePath());
        for (const auto& table : {"lessons", "versions", "selectors", "receipts"})
            QCOMPARE(sql.read(QString("SELECT count(*) FROM %1").arg(table)).toInt(), 0);
    }
    fixture.store.reset();
    QFile file(fixture.databasePath());
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto content = file.readAll();
    QVERIFY(!content.contains(fixture.draft().summary.toUtf8()));
    QVERIFY(!content.contains(fixture.draft().source.path.toUtf8()));
    QVERIFY(!QFile::exists(fixture.databasePath() + "-journal"));
}

void PrivateLessonsTest::sourceDeletionRemovesDependentDraft() {
    Fixture fixture;
    fixture.open();
    QVERIFY(fixture.store);
    fixture.enable();
    auto draft = fixture.draft();
    const auto version = fixture.approve("save-1", draft);
    QVERIFY(!version.id.isEmpty());
    QCOMPARE(fixture.search("with-receipt").matches.size(), 1);
    const auto path = draft.source.path;
    draft.source.path = "tests/Replaced.cpp";
    const auto edited = fixture.store->save(fixture.scope, "save-2", draft, version);
    QVERIFY(edited);
    QCOMPARE(fixture.store->sourceDeleted(fixture.scope, path), Status::Applied);
    QVERIFY(!fixture.store->preview(fixture.scope, edited->version));
    QCOMPARE(fixture.store->approve(fixture.scope, edited->version), Status::Unavailable);
    QVERIFY(fixture.store->receipts(fixture.scope, "with-receipt").isEmpty());
    QCOMPARE(fixture.store->sourceDeleted(fixture.scope, path), Status::Applied);
    QCOMPARE(fixture.store->cleanupStatus(fixture.scope)->completed, 1);
}

void PrivateLessonsTest::sourceDeletionDuringRecallClearsStoredCopies() {
    Fixture fixture;
    fixture.open();
    QVERIFY(fixture.store);
    fixture.enable();
    const auto version = fixture.approve("save-1", fixture.draft());
    QVERIFY(!version.id.isEmpty());
    QCOMPARE(fixture.search("before-source-deletion").matches.size(), 1);
    fixture.evidenceState = EvidenceState::Deleted;
    QCOMPARE(fixture.search("after-source-deletion").status, SearchStatus::Empty);
    QVERIFY(!fixture.store->preview(fixture.scope, version));
    QVERIFY(fixture.store->receipts(fixture.scope, "before-source-deletion").isEmpty());
    const auto cleanup = fixture.store->cleanupStatus(fixture.scope);
    QVERIFY(cleanup);
    QCOMPARE(cleanup->pending, 0);
    QCOMPARE(cleanup->completed, 1);
}

void PrivateLessonsTest::refusesUnsafeStorage() {
    Fixture fixture;
    fixture.open();
    QVERIFY(fixture.store);
    fixture.store.reset();
    QVERIFY(QFile::setPermissions(fixture.databasePath(), QFileDevice::ReadOwner |
                                                              QFileDevice::WriteOwner |
                                                              QFileDevice::ReadGroup));
    fixture.open();
    QVERIFY(!fixture.store);
}

QTEST_GUILESS_MAIN(PrivateLessonsTest)
#include "PrivateLessonsTest.moc"
