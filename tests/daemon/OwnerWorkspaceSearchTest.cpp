#include "workspace/OwnerWorkspaceSearch.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "TestSymlink.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>

#include <optional>

using namespace faifocode::daemon;

namespace {

constexpr int patience = 20'000;

bool writeFile(const QString& path, const QByteArray& bytes) {
    if (!QDir().mkpath(QFileInfo(path).path()))
        return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

struct Found final {
    QJsonArray items;
    int pages{0};
    bool truncated{false};
    bool timedOut{false};
    QString error;

    [[nodiscard]] QStringList paths() const {
        QStringList paths;
        for (const auto& item : items) {
            const auto path =
                item.isString() ? item.toString() : item.toObject()["path"].toString();
            if (!paths.contains(path))
                paths.append(path);
        }
        return paths;
    }
    [[nodiscard]] int matches() const {
        int count = 0;
        for (const auto& item : items)
            count += static_cast<int>(item.toObject()["matches"].toArray().size());
        return count;
    }
};

// Sends one operation and waits for its answer.
QJsonObject ask(OwnerWorkspaceSearch& search, const QString& type, const QJsonObject& payload,
                const QStringList& roots = {}) {
    // Shared: the answer may come after this gave up on it.
    const auto reply = std::make_shared<std::optional<QJsonObject>>();
    search.handle(type, payload, roots, [reply](const QJsonObject& answer) { *reply = answer; });
    if (!QTest::qWaitFor([&reply] { return reply->has_value(); }, patience))
        return {{"error_code", "no_answer"}};
    return **reply;
}

QString code(const QJsonObject& reply) { return reply.value("error_code").toString(); }

QJsonObject startPayload(const QString& id, const QString& root, const QString& kind,
                         const QJsonObject& extra = {}) {
    QJsonObject payload{{"search_id", id}, {"path", root}, {"kind", kind}};
    for (auto it = extra.begin(); it != extra.end(); ++it)
        payload.insert(it.key(), it.value());
    return payload;
}

// Runs a search to its end, as a window does.
Found run(OwnerWorkspaceSearch& search, const QString& root, const QString& kind,
          const QJsonObject& extra = {}) {
    Found found;
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    found.error = code(ask(search, "search.start", startPayload(id, root, kind, extra), {root}));
    qint64 cursor = 0;
    while (found.error.isEmpty()) {
        const auto reply = ask(search, "search.next", {{"search_id", id}, {"cursor", cursor}});
        found.error = code(reply);
        const auto items = reply.value("items").toArray();
        for (const auto& item : items)
            found.items.append(item);
        found.pages += items.isEmpty() ? 0 : 1;
        cursor = reply.value("cursor").toInteger();
        if (reply.value("done").toBool()) {
            found.truncated = reply.value("truncated").toBool();
            found.timedOut = reply.value("timed_out").toBool();
            break;
        }
    }
    return found;
}

} // namespace

// ADR 0144 phase 3: the search.* operations behind a machine window's Search and Quick Open.
class OwnerWorkspaceSearchTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir directory_;
    QString root_;

  private slots:
    void init() {
        QVERIFY(directory_.isValid());
        root_ = QFileInfo(directory_.path()).canonicalFilePath() + "/repo-" +
                QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(QDir().mkpath(root_));
        QCOMPARE(QProcess::execute("git", {"-C", root_, "init", "-q"}), 0);
    }

    void listsWhatGitDoesNotIgnore() {
        QVERIFY(writeFile(root_ + "/.gitignore", "build/\n*.log\n"));
        QVERIFY(writeFile(root_ + "/src/main.cpp", "int main() {}\n"));
        QVERIFY(writeFile(root_ + "/build/out.txt", "x"));
        QVERIFY(writeFile(root_ + "/run.log", "x"));
        OwnerWorkspaceSearch search;
        const auto found = run(search, root_, "files");
        QCOMPARE(found.error, QString());
        QCOMPARE(found.paths(), QStringList({".gitignore", "src/main.cpp"}));
        QVERIFY(!found.truncated && !found.timedOut);
        const auto one = run(search, root_, "files", {{"maximum_files", 1}});
        QCOMPARE(one.items.size(), 1);
        QVERIFY(one.truncated);
    }

    void findsTextWithEveryOption() {
        QVERIFY(writeFile(root_ + "/.gitignore", "ignored.txt\n"));
        QVERIFY(writeFile(root_ + "/ignored.txt", "needle\n"));
        QVERIFY(writeFile(root_ + "/a.txt", "one\n  Needle and needles\n"));
        QVERIFY(writeFile(root_ + "/docs/b.md", "needle\n"));
        OwnerWorkspaceSearch search;
        const auto all = run(search, root_, "text", {{"query", "needle"}});
        QCOMPARE(all.paths(), QStringList({"a.txt", "docs/b.md"}));
        QCOMPARE(all.matches(), 3);
        const auto first = all.items.at(0).toObject()["matches"].toArray().at(0).toArray();
        QCOMPARE(first.at(0).toInt(), 2);
        QCOMPARE(first.at(1).toInt(), 2);
        QCOMPARE(first.at(2).toInt(), 6);
        QVERIFY(first.at(3).toString().contains("Needle and needles"));

        QCOMPARE(run(search, root_, "text", {{"query", "needle"}, {"match_case", true}}).matches(),
                 2);
        QCOMPARE(run(search, root_, "text", {{"query", "needle"}, {"whole_word", true}}).matches(),
                 2);
        QCOMPARE(run(search, root_, "text", {{"query", "needles?$"}, {"regex", true}}).matches(),
                 2);
        QCOMPARE(run(search, root_, "text", {{"query", "needle"}, {"include", "!docs/**"}}).paths(),
                 QStringList{"a.txt"});
        QCOMPARE(run(search, root_, "text", {{"query", "needle"}, {"include", "*.md"}}).paths(),
                 QStringList{"docs/b.md"});
        QCOMPARE(run(search, root_, "text", {{"query", "("}, {"regex", true}}).error,
                 QString("invalid_pattern"));

        // A file open in the window is named, never read, and only when the globs keep it.
        const auto open =
            run(search, root_, "text", {{"query", "needle"}, {"open_files", QJsonArray{"a.txt"}}});
        QCOMPARE(open.items.at(0).toObject(), (QJsonObject{{"path", "a.txt"}, {"open", true}}));
        QCOMPARE(open.matches(), 1);
        QCOMPARE(run(search, root_, "text",
                     {{"query", "needle"},
                      {"include", "*.md"},
                      {"open_files", QJsonArray{"a.txt", "../a.txt"}}})
                     .paths(),
                 QStringList{"docs/b.md"});
    }

    void staysInsideARegisteredWorktree() {
        const auto outside = QFileInfo(directory_.path()).canonicalFilePath() + "/outside";
        QVERIFY(writeFile(outside + "/secret.txt", "needle\n"));
        QVERIFY(writeFile(root_ + "/inside.txt", "needle\n"));
        QVERIFY(QFile::link(outside, root_ + "/folder-link"));
        QVERIFY(QFile::link(outside + "/secret.txt", root_ + "/file-link.txt"));
        OwnerWorkspaceSearch search;
        QCOMPARE(run(search, root_, "text", {{"query", "needle"}}).paths(),
                 QStringList{"inside.txt"});

        const auto refused = [&](const QString& path) {
            return code(
                ask(search, "search.start", startPayload("refused", path, "files"), {root_}));
        };
        QCOMPARE(refused(outside), QString("outside_workspace"));
        QCOMPARE(refused(root_ + "/../outside"), QString("outside_workspace"));
        QCOMPARE(refused(root_ + "/folder-link"), QString("outside_workspace"));
        QCOMPARE(refused(root_ + "/missing"), QString("outside_workspace"));
        QCOMPARE(refused("repo"), QString("invalid_path"));
        QCOMPARE(refused(""), QString("invalid_path"));
        QCOMPARE(search.activeSearches(), 1);
    }

    void neitherListsNorReadsThroughAFolderLink() {
        const auto outside = root_ + "-outside";
        QVERIFY(writeFile(outside + "/secret.txt", "needle secret\n"));
        QVERIFY(writeFile(root_ + "/src/inside.txt", "needle\n"));
        // An NTFS junction on Windows: Git walks it as a folder.
        QCOMPARE(faifocode::test::createFolderLink(outside, root_ + "/src/linked"), QString());
        OwnerWorkspaceSearch search;
        QCOMPARE(run(search, root_, "files").paths(), QStringList{"src/inside.txt"});
        const auto found = run(search, root_, "text", {{"query", "needle"}});
        QCOMPARE(found.error, QString());
        QCOMPARE(found.paths(), QStringList{"src/inside.txt"});
    }

    void refusesAWorktreeReplacedByALink() {
#if !defined(Q_OS_UNIX)
        QSKIP("Needs symbolic links.");
#endif
        const auto outside = root_ + "-outside";
        QVERIFY(writeFile(outside + "/repo/secret.txt", "needle\n"));
        QVERIFY(writeFile(root_ + "/repo/inside.txt", "needle\n"));
        QCOMPARE(QProcess::execute("git", {"-C", root_ + "/repo", "init", "-q"}), 0);
        const QString registered = root_ + "/repo";
        // A path is no search id: a temporary folder's can be longer than an id may be.
        int started = 0;
        const auto begin = [&](OwnerWorkspaceSearch& search, const QString& path) {
            const auto id = QStringLiteral("replaced-%1").arg(++started);
            return code(ask(search, "search.start", startPayload(id, path, "files"), {registered}));
        };
        OwnerWorkspaceSearch search;
        QCOMPARE(run(search, registered, "text", {{"query", "needle"}}).paths(),
                 QStringList{"inside.txt"});

        // The registered folder itself becomes a link out.
        QVERIFY(QDir().rename(registered, root_ + "/kept"));
        QVERIFY(QFile::link(outside + "/repo", registered));
        QCOMPARE(begin(search, registered), QString("outside_workspace"));
        QCOMPARE(begin(search, outside + "/repo"), QString("outside_workspace"));

        // A folder above it does.
        QVERIFY(QFile::remove(registered));
        QVERIFY(QDir().rename(root_, root_ + "-moved"));
        QVERIFY(QFile::link(outside, root_));
        QCOMPARE(begin(search, registered), QString("outside_workspace"));

        // Back in place it is searched again.
        QVERIFY(QFile::remove(root_));
        QVERIFY(QDir().rename(root_ + "-moved", root_));
        QVERIFY(QDir().rename(root_ + "/kept", registered));
        QCOMPARE(run(search, registered, "text", {{"query", "needle"}}).paths(),
                 QStringList{"inside.txt"});
    }

    void readsNothingThroughALinkMadeAfterListing_data() {
        QTest::addColumn<QString>("replaced");
        QTest::addColumn<QStringList>("found");
        const QString last = "z.txt";
        QTest::newRow("file") << "/src/deep/a.txt" << QStringList{last};
        QTest::newRow("folder") << "/src/deep" << QStringList{last};
        QTest::newRow("folder above") << "/src" << QStringList{last};
        // The folder that was checked is still the one read.
        QTest::newRow("worktree") << "" << QStringList{"src/deep/a.txt", last};
    }

    void readsNothingThroughALinkMadeAfterListing() {
#if !defined(Q_OS_UNIX)
        QSKIP("Needs symbolic links.");
#endif
        QFETCH(const QString, replaced);
        QFETCH(const QStringList, found);
        const auto outside = root_ + "-outside";
        QVERIFY(writeFile(outside + "/src/deep/a.txt", "needle secret\n"));
        QVERIFY(writeFile(outside + "/z.txt", "needle secret\n"));
        QVERIFY(writeFile(root_ + "/src/deep/a.txt", "needle\n"));
        QVERIFY(writeFile(root_ + "/z.txt", "needle\n"));
        OwnerWorkspaceSearch search;
        bool swapped = false;
        search.setListedForTest([&] {
            swapped = QDir().rename(root_ + replaced, root_ + "-kept") &&
                      QFile::link(outside + replaced, root_ + replaced);
        });
        const auto result = run(search, root_, "text", {{"query", "needle"}});
        QVERIFY(swapped);
        QCOMPARE(result.error, QString());
        QCOMPARE(result.paths(), found);
        QVERIFY(!QJsonDocument(result.items).toJson().contains("secret"));
    }

    void pagesFitAFrameAndCanBeAskedForAgain() {
        QByteArray lines;
        for (int line = 0; line < 3000; ++line)
            lines += "needle " + QByteArray(280, '\x01') + "\n";
        QVERIFY(writeFile(root_ + "/many.txt", lines));
        OwnerWorkspaceSearch search;
        QCOMPARE(code(ask(search, "search.start",
                          startPayload("paged", root_, "text", {{"query", "needle"}}), {root_})),
                 QString());
        // The replayed request finds the search it started.
        QCOMPARE(code(ask(search, "search.start",
                          startPayload("paged", root_, "text", {{"query", "needle"}}), {root_})),
                 QString());
        QCOMPARE(search.activeSearches(), 1);
        qint64 cursor = 0;
        int matches = 0;
        bool more = true;
        for (bool done = false; !done;) {
            const QJsonObject request{{"search_id", "paged"}, {"cursor", cursor}};
            const auto reply = ask(search, "search.next", request);
            QCOMPARE(code(reply), QString());
            const auto items = reply.value("items").toArray();
            QVERIFY(QJsonDocument(reply).toJson(QJsonDocument::Compact).size() < 900 * 1024);
            if (!items.isEmpty())
                QCOMPARE(ask(search, "search.next", request).value("items").toArray(), items);
            for (const auto& item : items) {
                QVERIFY(more);
                matches += static_cast<int>(item.toObject()["matches"].toArray().size());
                more = item.toObject()["more"].toBool();
            }
            cursor = reply.value("cursor").toInteger();
            done = reply.value("done").toBool();
        }
        QCOMPARE(matches, 3000);
        QVERIFY(!more);
        QVERIFY(cursor > 2);
        QCOMPARE(code(ask(search, "search.next", {{"search_id", "paged"}, {"cursor", 0}})),
                 QString("invalid_cursor"));
        QCOMPARE(code(ask(search, "search.next", {{"search_id", "paged"}, {"cursor", 99999}})),
                 QString("invalid_cursor"));
    }

    void stopsAtItsLimits() {
        for (int file = 0; file < 50; ++file)
            QVERIFY(writeFile(root_ + QString("/file-%1.txt").arg(file), "needle needle\n"));
        OwnerWorkspaceSearch matches({.matches = 7}, nullptr);
        const auto few = run(matches, root_, "text", {{"query", "needle"}});
        QCOMPARE(few.matches(), 7);
        QVERIFY(few.truncated);
        OwnerWorkspaceSearch bytes({.resultBytes = 200}, nullptr);
        const auto small = run(bytes, root_, "files");
        QVERIFY(small.truncated);
        QVERIFY(!small.items.isEmpty() && small.items.size() < 50);
        OwnerWorkspaceSearch listing({.listingBytes = 100}, nullptr);
        const auto cut = run(listing, root_, "files");
        QVERIFY(cut.truncated);
        QVERIFY(cut.items.size() < 50);
        for (const auto& path : cut.paths())
            QVERIFY(QFile::exists(root_ + "/" + path));
        OwnerWorkspaceSearch files({.files = 5}, nullptr);
        QCOMPARE(run(files, root_, "files", {{"maximum_files", 1000}}).items.size(), 5);
        OwnerWorkspaceSearch time({.runMs = 0}, nullptr);
        const auto late = run(time, root_, "text", {{"query", "needle"}});
        QCOMPARE(late.error, QString());
        QVERIFY(late.truncated == late.timedOut);
    }

    void boundsRunningAndForgottenSearches() {
        QVERIFY(writeFile(root_ + "/a.txt", "needle\n"));
        OwnerWorkspaceSearch search({.searches = 2, .idleMs = 400}, nullptr);
        for (const QString id : {"one", "two"})
            QCOMPARE(code(ask(search, "search.start", startPayload(id, root_, "files"), {root_})),
                     QString());
        // Ended searches make room; running ones do not.
        QTRY_COMPARE(
            code(ask(search, "search.start", startPayload("three", root_, "files"), {root_})),
            QString());
        QCOMPARE(search.activeSearches(), 2);
        // Nobody asks: they are dropped.
        QTRY_COMPARE(search.activeSearches(), 0);
        QCOMPARE(code(ask(search, "search.next", {{"search_id", "three"}, {"cursor", 0}})),
                 QString("search_expired"));
        QCOMPARE(code(ask(search, "search.start", startPayload("", root_, "files"), {root_})),
                 QString("invalid_search"));
        QCOMPARE(code(ask(search, "search.start", startPayload("x", root_, "links"), {root_})),
                 QString("invalid_search"));
        QCOMPARE(code(ask(search, "search.other", {})), QString("unknown_operation"));
    }

    void cancelsWithoutHoldingUpTheHost() {
        // Thousands of files: long enough to be running when it is cancelled.
        for (int file = 0; file < 4000; ++file)
            QVERIFY(writeFile(root_ + QString("/d%1/f%2.txt").arg(file / 100).arg(file),
                              QByteArray(4096, 'a') + "\n"));
        OwnerWorkspaceSearch search;
        QElapsedTimer timer;
        timer.start();
        const auto payload = startPayload("long", root_, "text", {{"query", "b"}});
        QCOMPARE(code(ask(search, "search.start", payload, {root_})), QString());
        QString waiting;
        search.handle("search.next", {{"search_id", "long"}, {"cursor", 0}}, {},
                      [&waiting](const QJsonObject& reply) { waiting = code(reply); });
        QVERIFY(ask(search, "search.cancel", {{"search_id", "long"}}).value("ok").toBool());
        QVERIFY2(timer.elapsed() < 1000, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(waiting, QString("search_cancelled"));
        QCOMPARE(search.activeSearches(), 0);
        QVERIFY(ask(search, "search.cancel", {{"search_id", "long"}}).value("ok").toBool());
    }

    void listsALargeRepository() {
        // More files than a search lists unless asked for all of them.
        constexpr int count = 60'000;
        QDir folder(root_);
        for (int part = 0; part < count / 1000; ++part) {
            QVERIFY(folder.mkpath(QString("part-%1").arg(part)));
            for (int file = 0; file < 1000; ++file) {
                QFile empty(folder.filePath(QString("part-%1/file-%2.txt").arg(part).arg(file)));
                QVERIFY(empty.open(QIODevice::WriteOnly));
            }
        }
        OwnerWorkspaceSearch search;
        const auto usual = run(search, root_, "files");
        QCOMPARE(usual.items.size(), 50'000);
        QVERIFY(usual.truncated);
        QVERIFY(usual.pages > 1);
        const auto whole = run(search, root_, "files", {{"maximum_files", 200'000}});
        QCOMPARE(whole.items.size(), count);
        QVERIFY(!whole.truncated);
    }

    void onlyTheOwnerSearches() {
        QVERIFY(writeFile(root_ + "/a.txt", "needle\n"));
        LocalJournal journal(root_ + "-journal.db");
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        const auto request = [](const QString& type, const QJsonObject& payload) {
            return QJsonObject{{"protocol_version", protocol::currentVersion},
                               {"message_id", QUuid::createUuid().toString()},
                               {"message_type", type},
                               {"payload", payload}};
        };
        const auto deferred = [&](const QString& type, const QJsonObject& payload,
                                  const QString& client) {
            const auto reply = std::make_shared<std::optional<QJsonObject>>();
            host.handleCommandDeferred(request(type, payload), client,
                                       [reply](const QJsonObject& answer) { *reply = answer; });
            return QTest::qWaitFor([&reply] { return reply->has_value(); }, patience)
                       ? **reply
                       : QJsonObject{{"error_code", "no_answer"}};
        };
        const auto start = startPayload("owner", root_, "text", {{"query", "needle"}});
        QCOMPARE(code(deferred("search.start", start, "admin")), QString("outside_workspace"));
        QVERIFY(host.handleCommand(request("workspace.register", {{"path", root_}}), "admin")
                    .value("ok")
                    .toBool());
        for (const QString type : {"search.start", "search.next", "search.cancel"}) {
            QCOMPARE(code(deferred(type, start, "cloud-control-v2")), QString("forbidden"));
            QCOMPARE(code(host.handleCommand(request(type, start), "cloud-control-v2")),
                     QString("forbidden"));
        }
        QCOMPARE(code(deferred("search.start", start, "admin")), QString());
        QJsonArray items;
        for (qint64 cursor = 0; items.isEmpty();) {
            const auto reply =
                deferred("search.next", {{"search_id", "owner"}, {"cursor", cursor}}, "admin");
            QCOMPARE(code(reply), QString());
            items = reply.value("items").toArray();
            cursor = reply.value("cursor").toInteger();
            QVERIFY(!items.isEmpty() || !reply.value("done").toBool());
        }
        QCOMPARE(items.at(0).toObject()["path"].toString(), QString("a.txt"));
    }
};

QTEST_GUILESS_MAIN(OwnerWorkspaceSearchTest)
#include "OwnerWorkspaceSearchTest.moc"
