#include "workspace/OwnerAtlasBundles.h"
#include "TestSymlink.h"
#include "ipc/LocalIpcServer.h"
#include "protocol/DaemonProtocol.h"
#include "providers/CodexAdapter.h"
#include "runtime/SessionHost.h"
#include "storage/LocalJournal.h"
#include "workspace/OwnerWorkspaceFiles.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>
#include <QtTest>

#include <memory>
#include <optional>

#if !defined(Q_OS_WIN)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

using namespace faifocode::daemon;
namespace test = faifocode::test;

namespace {

constexpr int patience = 20'000;

QString code(const QJsonObject& reply) { return reply.value("error_code").toString(); }

QString message(const QJsonObject& reply) { return reply.value("error_message").toString(); }

QString sha256(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

bool writeFile(const QString& path, const QByteArray& bytes) {
    if (!QDir().mkpath(QFileInfo(path).path()))
        return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray manifest(const QString& title) {
    return QJsonDocument(
               QJsonObject{
                   {"version", 1},
                   {"title", title},
                   {"description", "What it shows"},
                   {"screens", QJsonArray{QJsonObject{
                                   {"id", "home"}, {"title", "Home"}, {"url", "home.html"}}}},
                   {"flows",
                    QJsonArray{QJsonObject{
                        {"id", "main"},
                        {"title", "Main"},
                        {"nodes", QJsonArray{QJsonObject{{"id", "n1"}, {"screen", "home"}}}}}}}})
        .toJson();
}

QJsonObject wanted(const QString& name, const QByteArray& bytes) {
    return {{"name", name}, {"size", bytes.size()}, {"sha256", sha256(bytes)}};
}

} // namespace

// fs.bundles/1: what a window on another computer reads of this machine's Atlas bundles.
class OwnerAtlasBundlesTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        directory_ = std::make_unique<QTemporaryDir>();
        QVERIFY(directory_->isValid());
        base_ = QFileInfo(directory_->path()).canonicalFilePath();
        root_ = base_ + "/checkout";
        bundle_ = root_ + "/docs/shop.ketatlas";
        QVERIFY(writeFile(bundle_ + "/atlas.json", manifest("Shop")));
        QVERIFY(writeFile(bundle_ + "/home.html", "<p>home</p>"));
        QVERIFY(writeFile(bundle_ + "/assets/icon.svg", "<svg/>"));
    }

    void findsTheBundlesOfACheckout() {
        QVERIFY(writeFile(root_ + "/broken.ketatlas/atlas.json", "{"));
        const auto reply = run("fs.find_bundles", {{"path", root_}});
        QCOMPARE(message(reply), QString());
        const auto bundles = reply["bundles"].toArray();
        QCOMPARE(bundles.size(), 1);
        const auto bundle = bundles.at(0).toObject();
        QCOMPARE(bundle["path"].toString(), QString("docs/shop.ketatlas/atlas.json"));
        QCOMPARE(bundle["title"].toString(), QString("Shop"));
        QCOMPARE(bundle["description"].toString(), QString("What it shows"));
        QCOMPARE(bundle["screens"].toInt(), 1);
        QCOMPARE(bundle["flow_count"].toInt(), 1);
        QCOMPARE(bundle["flows"].toArray(),
                 QJsonArray({QJsonObject{{"id", "main"}, {"title", "Main"}, {"screens", 1}}}));
        QCOMPARE(bundle["size"].toInteger(), manifest("Shop").size());
        QVERIFY(bundle["modified"].toInteger() > 0);
        QVERIFY(!reply["truncated"].toBool());
    }

    void describesOneBundleByItsManifest() {
        const auto one = [this](const QString& path) {
            return run("fs.find_bundles", {{"path", root_}, {"manifest", path}});
        };
        QCOMPARE(one(bundle_ + "/atlas.json")["bundles"].toArray().size(), 1);
        QCOMPARE(one(bundle_ + "/home.html")["bundles"].toArray().size(), 0);
        QCOMPARE(one(root_ + "/gone.ketatlas/atlas.json")["bundles"].toArray().size(), 0);
        QVERIFY(writeFile(base_ + "/other.ketatlas/atlas.json", manifest("Other")));
        QCOMPARE(code(one(base_ + "/other.ketatlas/atlas.json")), QString("outside_workspace"));
    }

    void aLongListOfBundlesSaysItWasCut() {
        OwnerAtlasBundles::Limits limits;
        limits.foundBytes = 600;
        for (int index = 0; index < 5; ++index)
            QVERIFY(writeFile(root_ + QString("/b%1.ketatlas/atlas.json").arg(index),
                              manifest("Bundle")));
        const auto reply = run("fs.find_bundles", {{"path", root_}}, limits);
        QVERIFY(reply["truncated"].toBool());
        QVERIFY(!reply["bundles"].toArray().isEmpty());
        QVERIFY(reply["bundles"].toArray().size() < 6);
    }

    void listsAndReadsEveryRegularFile() {
        const auto before = snapshot();
        const auto listing = run("fs.list_bundle", {{"path", bundle_}});
        QCOMPARE(message(listing), QString());
        const QJsonArray expected{wanted("assets/icon.svg", "<svg/>"),
                                  wanted("atlas.json", manifest("Shop")),
                                  wanted("home.html", "<p>home</p>")};
        QCOMPARE(listing["files"].toArray(), expected);
        QCOMPARE(listing["size"].toInteger(), manifest("Shop").size() + 17);
        const auto reply = run("fs.read_bundle", {{"path", bundle_}, {"files", expected}});
        QCOMPARE(message(reply), QString());
        const auto contents = reply["contents"].toArray();
        QCOMPARE(contents.size(), 3);
        QCOMPARE(QByteArray::fromBase64(contents.at(0).toString().toLatin1()), "<svg/>");
        QCOMPARE(QByteArray::fromBase64(contents.at(1).toString().toLatin1()), manifest("Shop"));
        QCOMPARE(QByteArray::fromBase64(contents.at(2).toString().toLatin1()), "<p>home</p>");
        // Reading a checkout leaves it as it was.
        QCOMPARE(snapshot(), before);
    }

    void namesTheFoldersWithoutFiles() {
        const auto folders = [this](const OwnerAtlasBundles::Limits& limits = {}) {
            const auto reply = run("fs.list_bundle", {{"path", bundle_}}, limits);
            return code(reply).isEmpty() ? reply["empty_folders"].toArray()
                                         : QJsonArray{code(reply)};
        };
        QCOMPARE(folders(), QJsonArray());
        QVERIFY(QDir().mkpath(bundle_ + "/screens/later"));
        QVERIFY(QDir().mkpath(bundle_ + "/assets/fonts"));
        QVERIFY(QDir().mkpath(bundle_ + "/.hidden/inner"));
        QVERIFY(writeFile(bundle_ + "/notes/.keep", "x"));
        QCOMPARE(folders(), QJsonArray({"assets/fonts", "notes", "screens/later"}));
        QVERIFY(writeFile(bundle_ + "/screens/later/first.html", "first"));
        QCOMPARE(folders(), QJsonArray({"assets/fonts", "notes"}));
        // Their names take their part of the reply.
        OwnerAtlasBundles::Limits limits;
        limits.nameBytes = 85;
        QCOMPARE(folders(limits), QJsonArray({"too_large"}));
    }

    void leavesOutLinksAndHiddenFiles() {
        QVERIFY(writeFile(base_ + "/secret.txt", "secret"));
        QVERIFY(writeFile(bundle_ + "/.env", "secret"));
        QVERIFY(writeFile(bundle_ + "/.git/config", "secret"));
        const auto failure = test::createSymlink(base_ + "/secret.txt", bundle_ + "/outside.txt");
        if (!failure.isEmpty())
            QSKIP(qPrintable(failure));
        QCOMPARE(test::createSymlink(bundle_ + "/home.html", bundle_ + "/inside.html"), QString());
        QCOMPARE(test::createFolderLink(base_, bundle_ + "/folder"), QString());
        const auto listing = run("fs.list_bundle", {{"path", bundle_}});
        QCOMPARE(message(listing), QString());
        QCOMPARE(listing["files"].toArray().size(), 3);
        QCOMPARE(listing["left_out"].toObject(),
                 QJsonObject({{"links", 3}, {"hidden", 2}, {"other", 0}}));
        // Asked for by name they are refused as well.
        for (const QString name : {"outside.txt", "folder/secret.txt"})
            QCOMPARE(code(readFile(name, "secret")), QString("conflict"));
        QCOMPARE(code(readFile("inside.html", "<p>home</p>")), QString("conflict"));
        for (const QString name : {".env", ".git/config", "../../../secret.txt", "a//b", "",
                                   "assets/../home.html", "/home.html"})
            QCOMPARE(code(readFile(name, "secret")), QString("invalid_request"));
    }

    void aBundleBehindALinkDoesNotOpen() {
        QVERIFY(writeFile(base_ + "/away/x.ketatlas/atlas.json", manifest("Away")));
        const auto failure = test::createFolderLink(base_ + "/away", root_ + "/away");
        if (!failure.isEmpty())
            QSKIP(qPrintable(failure));
        QCOMPARE(code(run("fs.list_bundle", {{"path", root_ + "/away/x.ketatlas"}})),
                 QString("outside_workspace"));
        QCOMPARE(test::createFolderLink(root_ + "/docs", root_ + "/again"), QString());
        QCOMPARE(code(run("fs.list_bundle", {{"path", root_ + "/again/shop.ketatlas"}})),
                 QString("linked"));
        QCOMPARE(test::createFolderLink(bundle_, root_ + "/alias.ketatlas"), QString());
        QCOMPARE(code(run("fs.list_bundle", {{"path", root_ + "/alias.ketatlas"}})),
                 QString("linked"));
    }

    void opensOnlyBundlesOfRegisteredCheckouts() {
        QVERIFY(writeFile(base_ + "/other.ketatlas/atlas.json", manifest("Other")));
        const auto list = [this](const QString& path) {
            return code(run("fs.list_bundle", {{"path", path}}));
        };
        QCOMPARE(list(base_ + "/other.ketatlas"), QString("outside_workspace"));
        QCOMPARE(list(root_ + "/../other.ketatlas"), QString("outside_workspace"));
        QCOMPARE(list("docs/shop.ketatlas"), QString("invalid_path"));
        QCOMPARE(list(root_ + "/docs"), QString("invalid_path"));
        QCOMPARE(list(root_ + "/docs/gone.ketatlas"), QString("not_found"));
        QVERIFY(writeFile(root_ + "/file.ketatlas", "a file"));
        QCOMPARE(list(root_ + "/file.ketatlas"), QString("not_found"));
        QCOMPARE(list(bundle_ + "/"), QString());
    }

    void aFileThatChangedSinceTheListingIsAConflict() {
        QCOMPARE(code(readFile("home.html", "<p>home</p>")), QString());
        QVERIFY(writeFile(bundle_ + "/home.html", "<p>HOME</p>"));
        QCOMPARE(code(readFile("home.html", "<p>home</p>")), QString("conflict"));
        QVERIFY(writeFile(bundle_ + "/home.html", "<p>longer than before</p>"));
        QCOMPARE(code(readFile("home.html", "<p>home</p>")), QString("conflict"));
        QVERIFY(QFile::remove(bundle_ + "/home.html"));
        QCOMPARE(code(readFile("home.html", "<p>home</p>")), QString("conflict"));
        QVERIFY(QDir().mkpath(bundle_ + "/home.html"));
        QCOMPARE(code(readFile("home.html", "<p>home</p>")), QString("conflict"));
        QVERIFY(QDir().rmdir(bundle_ + "/home.html"));
        QVERIFY(writeFile(base_ + "/secret.txt", "<p>home</p>"));
        // Even a link to the very same content is not followed.
        if (test::createSymlink(base_ + "/secret.txt", bundle_ + "/home.html").isEmpty())
            QCOMPARE(code(readFile("home.html", "<p>home</p>")), QString("conflict"));
    }

    void oneReadIsBounded() {
        const auto read = [this](const QJsonArray& files) {
            return code(run("fs.read_bundle", {{"path", bundle_}, {"files", files}}));
        };
        QCOMPARE(read({}), QString("invalid_request"));
        QJsonArray many;
        for (int index = 0; index <= OwnerAtlasBundles::maximumReadFiles; ++index)
            many.append(wanted("home.html", "<p>home</p>"));
        QCOMPARE(read(many), QString("invalid_request"));
        many.removeLast();
        QCOMPARE(read(many), QString());
        const QByteArray half(OwnerAtlasBundles::maximumReadBytes / 2, 'x');
        QVERIFY(writeFile(bundle_ + "/half.bin", half));
        const auto file = wanted("half.bin", half);
        const auto reply =
            run("fs.read_bundle", {{"path", bundle_}, {"files", QJsonArray{file, file}}});
        QCOMPARE(code(reply), QString());
        // The largest reply still fits one frame of the local socket.
        QVERIFY(QJsonDocument(reply).toJson(QJsonDocument::Compact).size() < 1'000'000);
        QCOMPARE(read({file, file, wanted("home.html", "<p>home</p>")}),
                 QString("invalid_request"));
    }

    void aLimitStopsBeforeAnythingIsHashed() {
        const auto list = [this](const OwnerAtlasBundles::Limits& limits) {
            return run("fs.list_bundle", {{"path", bundle_}}, limits);
        };
        OwnerAtlasBundles::Limits limits;
        limits.files = 3;
        limits.entries = 4;
        limits.depth = 2;
        limits.fileBytes = manifest("Shop").size();
        limits.bundleBytes = manifest("Shop").size() + 17;
        QCOMPARE(message(list(limits)), QString());

        auto fewer = limits;
        fewer.files = 2;
        QCOMPARE(code(list(fewer)), QString("too_large"));
        QVERIFY(message(list(fewer)).contains("2 files"));
        fewer = limits;
        fewer.entries = 3;
        QCOMPARE(code(list(fewer)), QString("too_large"));
        fewer = limits;
        fewer.depth = 1;
        QCOMPARE(code(list(fewer)), QString("too_large"));
        fewer = limits;
        --fewer.fileBytes;
        QCOMPARE(code(list(fewer)), QString("too_large"));
        QVERIFY(message(list(fewer)).contains("atlas.json"));
        fewer = limits;
        --fewer.bundleBytes;
        QCOMPARE(code(list(fewer)), QString("too_large"));
        fewer = limits;
        fewer.nameBytes = 20;
        QCOMPARE(code(list(fewer)), QString("too_large"));

        // Left out entries count towards the visit, not towards the files.
        QVERIFY(writeFile(bundle_ + "/.hidden", "x"));
        QCOMPARE(code(list(limits)), QString("too_large"));
        ++limits.entries;
        QCOMPARE(message(list(limits)), QString());

#if !defined(Q_OS_WIN)
        // A sparse file of a terabyte: hashing it first would take far longer than the test waits.
        const QString huge = bundle_ + "/huge.bin";
        QVERIFY(writeFile(huge, {}));
        QCOMPARE(::truncate(QFile::encodeName(huge).constData(), off_t(1) << 40), 0);
        QElapsedTimer elapsed;
        elapsed.start();
        QCOMPARE(code(run("fs.list_bundle", {{"path", bundle_}})), QString("too_large"));
        QVERIFY(elapsed.elapsed() < 5'000);
#endif
    }

    void theLargestListingFitsAFrame() {
        const OwnerAtlasBundles::Limits limits;
        const QString padding(int(limits.nameBytes / limits.files) - 12, u'n');
        for (int index = 0; index < limits.files - 3; ++index)
            QVERIFY(writeFile(
                bundle_ + QString("/%1%2").arg(index, 5, 10, QChar(u'0')).arg(padding), {}));
        const auto reply = run("fs.list_bundle", {{"path", bundle_}});
        QCOMPARE(message(reply), QString());
        QCOMPARE(reply["files"].toArray().size(), limits.files);
        QVERIFY(QJsonDocument(reply).toJson(QJsonDocument::Compact).size() < 1'000'000);
    }

#if !defined(Q_OS_WIN)
    void aPipeDoesNotHoldTheDaemon() {
        const QString pipe = bundle_ + "/pipe";
        QCOMPARE(::mkfifo(QFile::encodeName(pipe).constData(), 0600), 0);
        QElapsedTimer elapsed;
        elapsed.start();
        const auto listing = run("fs.list_bundle", {{"path", bundle_}});
        QCOMPARE(message(listing), QString());
        QCOMPARE(listing["left_out"].toObject()["other"].toInt(), 1);
        QCOMPARE(code(readFile("pipe", {})), QString("conflict"));
        QVERIFY(elapsed.elapsed() < 5'000);
    }

    void aFileThatMayNotBeReadIsNamed() {
        if (::geteuid() == 0)
            QSKIP("root reads every file");
        QVERIFY(QFile::setPermissions(bundle_ + "/home.html", {}));
        const auto reply = run("fs.list_bundle", {{"path", bundle_}});
        QCOMPARE(code(reply), QString("unreadable"));
        QVERIFY(message(reply).contains("home.html"));
    }
#endif

#if defined(Q_OS_LINUX)
    void leavesOutNamesThatAreNotText() {
        const QByteArray path = QFile::encodeName(bundle_) + "/bad\xff.html";
        const int file = ::creat(path.constData(), 0600);
        QVERIFY(file >= 0);
        ::close(file);
        const auto listing = run("fs.list_bundle", {{"path", bundle_}});
        QCOMPARE(message(listing), QString());
        QCOMPARE(listing["files"].toArray().size(), 3);
        QCOMPARE(listing["left_out"].toObject()["other"].toInt(), 1);
    }
#endif

    void onlyTheOwnerReadsBundles() {
        LocalJournal journal(base_ + "/journal.db");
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
        QVERIFY(protocol::features(protocol::currentMinor).contains("fs.bundles/1"));
        QCOMPARE(code(deferred("fs.list_bundle", {{"path", bundle_}}, "admin")),
                 QString("outside_workspace"));
        QCOMPARE(QProcess::execute("git", {"-C", root_, "init", "-q"}), 0);
        QVERIFY(host.handleCommand(request("workspace.register", {{"path", root_}}), "admin")
                    .value("ok")
                    .toBool());
        for (const QString type : {"fs.find_bundles", "fs.list_bundle", "fs.read_bundle"}) {
            const QJsonObject payload{{"path", type == "fs.find_bundles" ? root_ : bundle_},
                                      {"files", QJsonArray{wanted("home.html", "<p>home</p>")}}};
            QCOMPARE(code(deferred(type, payload, "cloud-control-v2")), QString("forbidden"));
            QCOMPARE(code(host.handleCommand(request(type, payload), "cloud-control-v2")),
                     QString("forbidden"));
            QCOMPARE(code(host.handleCommand(request(type, payload), "admin")),
                     QString("async_required"));
            const auto reply = deferred(type, payload, "admin");
            QVERIFY2(reply["ok"].toBool(), qPrintable(message(reply)));
        }
    }

    // Found on a real host: over a slow link three full answers were ready before the first was
    // read, and the engine took the window for a client that had stopped reading.
    // One that asks for much more than a window does and reads nothing is let go, so that the
    // engine does not keep its answers without end.
    void aSlowReaderGetsEveryAnswer_data() {
        QTest::addColumn<int>("requests");
        QTest::addColumn<bool>("kept");
        QTest::newRow("a window's most") << 16 << true;
        QTest::newRow("far more than a window") << 64 << false;
    }
    void aSlowReaderGetsEveryAnswer() {
        QFETCH(int, requests);
        QFETCH(bool, kept);
        const QByteArray large(500 * 1024, 'a');
        QVERIFY(writeFile(bundle_ + "/large.html", large));
        // Listing this takes a while: every request arrives before the first answer is ready.
        const QString heavy = root_ + "/heavy.ketatlas";
        for (const auto* name : {"a", "b", "c"}) {
            QVERIFY(writeFile(heavy + "/" + name + ".bin", "0"));
            QVERIFY(QFile::resize(heavy + "/" + name + ".bin", 16 * 1024 * 1024));
        }
        QCOMPARE(QProcess::execute("git", {"-C", root_, "init", "-q"}), 0);
        LocalJournal journal(base_ + "/journal.db");
        CodexAdapter adapter("/nonexistent/faifocode-test-codex");
        SessionHost host(&journal, &adapter);
        LocalIpcServer server(&host, "fc-" + QUuid::createUuid().toString(QUuid::Id128).left(12),
                              "fixture-token");
        QVERIFY2(server.listen(), qPrintable(server.errorString()));

        QLocalSocket socket;
        socket.setReadBufferSize(1024); // What is not read stays with the engine.
        socket.connectToServer(server.fullServerName());
        QTRY_COMPARE_WITH_TIMEOUT(socket.state(), QLocalSocket::ConnectedState, patience);
        QByteArray buffer;
        QList<QJsonObject> replies;
        const auto readReplies = [&] {
            buffer += socket.readAll();
            while (buffer.size() >= 4) {
                const auto length = qsizetype(qFromBigEndian<quint32>(buffer.constData()));
                if (buffer.size() - 4 < length)
                    break;
                const auto frame = QJsonDocument::fromJson(buffer.mid(4, length)).object();
                if (frame.contains("correlation_id"))
                    replies.append(frame.value("payload").toObject());
                buffer.remove(0, 4 + length);
            }
            return replies.size();
        };
        const auto ask = [&socket](const QString& type, const QJsonObject& payload) {
            socket.write(protocol::encodeFrame(
                {{"protocol_version", protocol::currentVersion},
                 {"message_id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
                 {"message_type", type},
                 {"sent_at", protocol::timestamp()},
                 {"payload", payload}}));
        };
        ask("daemon.hello", {{"token", "fixture-token"}, {"client_id", "desktop-test"}});
        QTRY_COMPARE_WITH_TIMEOUT(readReplies(), 1, patience);
        ask("workspace.register", {{"path", root_}});
        QTRY_COMPARE_WITH_TIMEOUT(readReplies(), 2, patience);
        QVERIFY2(replies.last().value("ok").toBool(), qPrintable(message(replies.last())));

        constexpr int listings = 2; // As many as the engine works on at once.
        for (int index = 0; index < listings; ++index)
            ask("fs.list_bundle", {{"path", heavy}});
        for (int index = 0; index < requests; ++index)
            ask("fs.read_bundle",
                {{"path", bundle_}, {"files", QJsonArray{wanted("large.html", large)}}});
        if (!kept) {
            // Seen from the engine: with its read buffer full, this socket does not notice.
            QTRY_COMPARE_WITH_TIMEOUT(server.findChildren<QLocalSocket*>().size(), 0, patience);
            socket.setReadBufferSize(0);
            QTRY_VERIFY_WITH_TIMEOUT(
                (readReplies(), socket.state() == QLocalSocket::UnconnectedState), patience);
            QVERIFY(replies.size() < 2 + listings + requests);
            return;
        }
        QTest::qWait(1'000); // Time for every answer to be ready while none is read.
        QCOMPARE(server.findChildren<QLocalSocket*>().size(), 1);
        socket.setReadBufferSize(0);
        QTRY_COMPARE_WITH_TIMEOUT(readReplies(), 2 + listings + requests, patience);
        // Two threads answer, so a file can come before the second listing.
        int files = 0;
        for (const auto& reply : replies.mid(2)) {
            QVERIFY2(reply.value("ok").toBool(), qPrintable(message(reply)));
            if (!reply.contains("contents"))
                continue;
            ++files;
            QCOMPARE(QByteArray::fromBase64(
                         reply.value("contents").toArray().first().toString().toLatin1()),
                     large);
        }
        QCOMPARE(files, requests);
        QCOMPARE(socket.state(), QLocalSocket::ConnectedState);
    }

  private:
    QJsonObject run(const QString& type, const QJsonObject& payload,
                    const OwnerAtlasBundles::Limits& limits = {}) const {
        return OwnerAtlasBundles::run({root_}, type, payload, limits);
    }
    QJsonObject readFile(const QString& name, const QByteArray& bytes) const {
        return run("fs.read_bundle",
                   {{"path", bundle_}, {"files", QJsonArray{wanted(name, bytes)}}});
    }
    QStringList snapshot() const {
        QStringList entries;
        QDirIterator iterator(root_, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
                              QDirIterator::Subdirectories);
        while (iterator.hasNext()) {
            // Asked for each one: the dates Windows gives while listing a folder can be old.
            const QFileInfo entry(iterator.next());
            entries.append(QString("%1 %2 %3")
                               .arg(entry.filePath())
                               .arg(entry.size())
                               .arg(entry.lastModified().toMSecsSinceEpoch()));
        }
        entries.sort();
        return entries;
    }

    std::unique_ptr<QTemporaryDir> directory_;
    QString base_;
    QString root_;
    QString bundle_;
};

QTEST_GUILESS_MAIN(OwnerAtlasBundlesTest)
#include "OwnerAtlasBundlesTest.moc"
