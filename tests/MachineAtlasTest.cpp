// Atlas bundles of a Linux machine on this computer: the copy that viewers read, over a fake
// machine that answers fs.find_bundles, fs.list_bundle, fs.read_bundle and fs.read_part.
#include "app/AtlasConversationPanel.h"
#include "app/MachineAtlasResults.h"
#include "atlas/AtlasTab.h"
#include "atlas/AtlasText.h"
#include "atlas/AtlasThumbnailCache.h"
#include "atlas/ManagedAtlasViewers.h"
#include "machine/MachineAtlasCopies.h"
#include "machine/MachineAtlasListing.h"
#include "machine/MachineAtlasNames.h"
#include "workspace/AtlasIndex.h"

#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QPointer>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextDocumentFragment>
#include <QTimer>
#include <QWidget>
#include <QtTest>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <tuple>
#include <utility>

using faifocode::AtlasDescriptor;
using faifocode::AtlasIndex;
using faifocode::MachineAtlasCopies;
using faifocode::MachineAtlasCopy;
using faifocode::MachineAtlasFile;
using faifocode::MachineAtlasFiles;
using faifocode::MachineAtlasFolder;
using Status = faifocode::MachineAtlasCopy::Status;

namespace {

const QString bundlePath = QStringLiteral("/srv/repo/design/app.ketatlas");
// Short enough for a test, and still in the order the real ones have.
constexpr MachineAtlasCopy::Timing quick{5, 40, {5, 10, 15}};

QString digest(const QByteArray& bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QByteArray manifest(const QByteArray& title) {
    return R"({"version":1,"title":")" + title + R"(","screens":[],"flows":[]})";
}

QByteArray contents(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool put(const QString& path, const QByteArray& bytes) {
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(bytes) == bytes.size();
}

AtlasDescriptor atlasOn(const QString& machineId, const QString& directory = bundlePath) {
    AtlasDescriptor atlas;
    atlas.directory = directory;
    atlas.path = directory + "/atlas.json";
    atlas.workspaceRoot = "/srv/repo";
    atlas.title = "App";
    atlas.machineId = machineId;
    atlas.machineName = "build box";
    return atlas;
}

// One bundle of a machine. Replies come from the event loop, as they do over a connection.
class FakeMachine final : public QObject {
  public:
    std::map<QString, QByteArray> files;
    QStringList emptyFolders;
    QJsonObject leftOut;
    QStringList requests;
    QStringList read; // The names asked for, in order.
    int waiting{0};   // Requests without an answer yet, and the most there were at once.
    int mostWaiting{0};
    bool silent{false};
    // Runs before a request is answered.
    std::function<void(const QString& type)> before;
    // Replaces the bytes that a read returns.
    std::function<QByteArray(const QString& name, const QByteArray& bytes)> altered;
    std::function<QJsonObject(const QString& type)> refusal;
    // The requests this names get no answer but the one the test gives through `late`.
    std::function<bool(const QString& type, const QJsonObject& payload)> held;
    QList<MachineAtlasCopy::Reply> late;

    MachineAtlasCopy::Call call() {
        return [this](const QString& type, const QJsonObject& payload,
                      const MachineAtlasCopy::Reply& reply) {
            requests.append(type);
            if (silent)
                return;
            if (held && held(type, payload)) {
                late.append(reply);
                return;
            }
            mostWaiting = std::max(mostWaiting, ++waiting);
            QTimer::singleShot(0, this, [this, type, payload, reply] {
                --waiting;
                if (before)
                    before(type);
                const auto result = answer(type, payload);
                reply(result, result.value("error").toString());
            });
        };
    }
    [[nodiscard]] int count(const QString& type) const { return int(requests.count(type)); }

  private:
    static QJsonObject refused(const QString& code) {
        return {{"ok", false}, {"error_code", code}, {"error", "The machine said " + code + "."}};
    }
    QJsonObject answer(const QString& type, const QJsonObject& payload) {
        if (refusal)
            if (const auto reply = refusal(type); !reply.isEmpty())
                return refused(reply.value("error_code").toString());
        if (type == "fs.list_bundle") {
            if (files.empty())
                return refused("not_found");
            QJsonArray listed;
            for (const auto& [name, bytes] : files)
                listed.append(
                    QJsonObject{{"name", name}, {"size", bytes.size()}, {"sha256", digest(bytes)}});
            return {{"ok", true},
                    {"files", listed},
                    {"empty_folders", QJsonArray::fromStringList(emptyFolders)},
                    {"left_out", leftOut}};
        }
        if (type == "fs.read_bundle") {
            QJsonArray all;
            const auto wanted = payload.value("files").toArray();
            for (const auto& value : wanted) {
                const auto name = value.toObject().value("name").toString();
                read.append(name);
                const auto found = files.find(name);
                if (found == files.end() ||
                    digest(found->second) != value.toObject().value("sha256").toString())
                    return refused("conflict");
                const auto bytes = altered ? altered(name, found->second) : found->second;
                all.append(QString::fromLatin1(bytes.toBase64()));
            }
            return {{"ok", true}, {"contents", all}};
        }
        if (type == "fs.read_part") {
            const auto name = payload.value("path").toString().mid(bundlePath.size() + 1);
            const auto offset = payload.value("offset").toInteger();
            if (offset == 0)
                read.append(name);
            const auto bytes = altered ? altered(name, files[name]) : files[name];
            return {
                {"ok", true},
                {"size", bytes.size()},
                {"revision", "r1"},
                {"content_base64", QString::fromLatin1(bytes.mid(offset, 512 * 1024).toBase64())}};
        }
        return refused("invalid_request");
    }
};

} // namespace

class MachineAtlasTest final : public QObject {
    Q_OBJECT

  public slots:
    void openUrl(const QUrl&) {} // Never a real browser.

  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QDesktopServices::setUrlHandler("http", this, "openUrl");
    }
    void cleanupTestCase() { QDesktopServices::unsetUrlHandler("http"); }

    // --- Names -----------------------------------------------------------------------------

    void namesThatCannotBeCopied_data() {
        QTest::addColumn<QStringList>("names");
        QTest::addColumn<bool>("windows");
        QTest::addColumn<bool>("refused");
        const QString composed = QString::fromUtf8("caf\xc3\xa9.html");
        const QString decomposed = QString::fromUtf8("cafe\xcc\x81.html");
        QTest::newRow("plain") << QStringList{"atlas.json", "screens/a.html", "screens/b.html"}
                               << true << false;
        QTest::newRow("unicode") << QStringList{composed} << true << false;
        QTest::newRow("case") << QStringList{"A.html", "a.html"} << false << true;
        QTest::newRow("folder case")
            << QStringList{"Screens/a.html", "screens/b.html"} << false << true;
        QTest::newRow("unicode form") << QStringList{composed, decomposed} << false << true;
        QTest::newRow("file and folder") << QStringList{"a", "a/b.html"} << false << true;
        QTest::newRow("folder and file") << QStringList{"a/b.html", "a"} << false << true;
        QTest::newRow("twice") << QStringList{"a.html", "a.html"} << false << true;
        QTest::newRow("parent") << QStringList{"../atlas.json"} << false << true;
        QTest::newRow("inner parent") << QStringList{"a/../../b"} << false << true;
        QTest::newRow("absolute") << QStringList{"/etc/hosts"} << false << true;
        QTest::newRow("empty") << QStringList{""} << false << true;
        QTest::newRow("empty part") << QStringList{"a//b"} << false << true;
        QTest::newRow("hidden") << QStringList{"a/.git"} << false << true;
        QTest::newRow("null") << QStringList{QString::fromLatin1("a\0b", 3)} << false << true;
        QTest::newRow("backslash") << QStringList{"a\\..\\b"} << true << true;
        QTest::newRow("backslash elsewhere") << QStringList{"a\\b"} << false << false;
        QTest::newRow("drive") << QStringList{"c:evil"} << true << true;
        QTest::newRow("device") << QStringList{"screens/NUL.html"} << true << true;
        QTest::newRow("trailing dot") << QStringList{"a."} << true << true;
    }
    void namesThatCannotBeCopied() {
        QFETCH(QStringList, names);
        QFETCH(bool, windows);
        QFETCH(bool, refused);
        QCOMPARE(!faifocode::machine_atlas::refusedNames(names, windows).isEmpty(), refused);
    }

    // --- Folder ----------------------------------------------------------------------------

    void theFolderHoldsExactlyWhatIsWanted() {
        QTemporaryDir parent;
        MachineAtlasFolder folder(parent.path());
        QVERIFY(folder.isValid());
#ifdef Q_OS_UNIX
        QCOMPARE(QFileInfo(QFileInfo(folder.bundle()).path()).permissions() &
                     (QFileDevice::ReadGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther |
                      QFileDevice::ExeOther),
                 QFileDevice::Permissions{});
#endif
        const auto update = [&folder](const std::map<QString, QByteArray>& all,
                                      const QStringList& arrivedNames) {
            MachineAtlasFiles wanted;
            for (const auto& [name, bytes] : all)
                wanted.insert(name, {bytes.size(), digest(bytes)});
            QHash<QString, QString> arrived;
            for (const auto& name : arrivedNames) {
                arrived.insert(name, folder.arriving(int(arrived.size())));
                put(arrived.value(name), all.at(name));
            }
            QString error;
            return folder.install(wanted, arrived, &error) && error.isEmpty();
        };
        const auto onDisk = [&folder] {
            QStringList found;
            QDirIterator files(folder.bundle(), QDir::Files, QDirIterator::Subdirectories);
            while (files.hasNext())
                found.append(QDir(folder.bundle()).relativeFilePath(files.next()));
            found.sort();
            return found;
        };
        QVERIFY(update({{"atlas.json", "1"}, {"a/deep/one.html", "one"}, {"b", "b"}},
                       {"atlas.json", "a/deep/one.html", "b"}));
        QCOMPARE(onDisk(), (QStringList{"a/deep/one.html", "atlas.json", "b"}));

        // A file becomes a folder, a folder a file, and a name changes only its case.
        QVERIFY(update({{"atlas.json", "2"}, {"a", "file"}, {"b/two.html", "two"}},
                       {"atlas.json", "a", "b/two.html"}));
        QCOMPARE(onDisk(), (QStringList{"a", "atlas.json", "b/two.html"}));
        QVERIFY(update({{"atlas.json", "2"}, {"A", "upper"}}, {"A"}));
        QCOMPARE(onDisk(), (QStringList{"A", "atlas.json"}));
        QCOMPARE(contents(folder.bundle() + "/A"), QByteArray("upper"));
        QCOMPARE(contents(folder.bundle() + "/atlas.json"), QByteArray("2"));
        QVERIFY(!QFileInfo::exists(folder.bundle() + "/b"));
        QCOMPARE(folder.files().size(), 2);
    }

    void aFolderThatCannotBeMadeHasNoPath() {
        QTemporaryDir parent;
        QVERIFY(put(parent.filePath("taken"), "a file"));
        const MachineAtlasFolder folder(parent.filePath("taken"));
        QVERIFY(!folder.isValid());
        QVERIFY(folder.bundle().isEmpty());
    }

    void onlyUnusedCopiesAreRemoved() {
        QTemporaryDir parent;
        QString used;
        {
            MachineAtlasFolder folder(parent.path());
            used = QFileInfo(folder.bundle()).path();
            // What a crashed app leaves: a lock that names a process that is gone.
            const QString crashed = parent.filePath("copy-crashd");
            QVERIFY(put(crashed + "/in-use.lock", "999999\nfaifocode\n\n"));
            QVERIFY(put(crashed + "/bundle.ketatlas/atlas.json", "{}"));
            // Another app may be making this one now.
            QVERIFY(put(parent.filePath("copy-newone") + "/x", "x"));
            QVERIFY(put(parent.filePath("other/x"), "x"));
            MachineAtlasFolder::removeLeftovers(parent.path());
            QVERIFY(folder.isValid());
            QVERIFY(QFileInfo::exists(folder.bundle()));
            QVERIFY(!QFileInfo::exists(crashed));
            QVERIFY(QFileInfo::exists(parent.filePath("copy-newone")));
            QVERIFY(QFileInfo::exists(parent.filePath("other/x")));
        }
        QVERIFY(!QFileInfo::exists(used));
    }

    // --- Copy ------------------------------------------------------------------------------

    void aBundleIsCopiedAndThenOnlyWhatChanged() {
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("First")},
                         {"screens/a.html", "a"},
                         {"screens/b.html", "b"},
                         {"big.png", QByteArray(1'300'000, 'p')}};
        machine.leftOut = {{"links", 2}, {"hidden", 5}, {"other", 1}};
        MachineAtlasCopy copy(atlasOn("m"), machine.call(), quick);
        QSignalSpy content(&copy, &MachineAtlasCopy::contentChanged);
        QVERIFY(!copy.ready());
        QTRY_COMPARE(copy.status(), Status::Current);
        QCOMPARE(content.size(), 1);
        QVERIFY(copy.ready());
        QVERIFY(copy.problem().isEmpty());
        QCOMPARE(copy.leftOut(), 3);
        QCOMPARE(copy.served().title, "First");
        QCOMPARE(copy.served().directory, copy.folder());
        QVERIFY(!copy.served().onMachine());
        QCOMPARE(contents(copy.folder() + "/screens/b.html"), QByteArray("b"));
        QCOMPARE(contents(copy.folder() + "/big.png"), machine.files["big.png"]);
        // The large file came in parts, the others together.
        QCOMPARE(machine.count("fs.read_part"), 3);
        QCOMPARE(machine.count("fs.read_bundle"), 1);

        machine.read.clear();
        machine.files["screens/b.html"] = "changed";
        machine.files["new.html"] = "new";
        machine.files.erase("screens/a.html");
        QSignalSpy listed(&copy, &MachineAtlasCopy::filesListed);
        for (int notice = 0; notice < 20; ++notice)
            copy.noteChanged();
        QTRY_COMPARE(content.size(), 2);
        QCOMPARE(machine.read, (QStringList{"new.html", "screens/b.html"}));
        QCOMPARE(machine.count("fs.list_bundle"), 2);
        QCOMPARE(listed.size(), 1);
        QVERIFY(!QFileInfo::exists(copy.folder() + "/screens/a.html"));
        QCOMPARE(contents(copy.folder() + "/screens/b.html"), QByteArray("changed"));

        // A notice without a change reads the listing and no file.
        machine.read.clear();
        copy.noteChanged();
        QTRY_COMPARE(machine.count("fs.list_bundle"), 3);
        QTRY_COMPARE(copy.status(), Status::Current);
        QVERIFY(machine.read.isEmpty());
        QCOMPARE(content.size(), 2);
    }

    void manyFilesTakeFewRequestsAtOnce() {
        FakeMachine machine;
        machine.files["atlas.json"] = manifest("Many");
        for (int index = 0; index < 900; ++index)
            machine.files[QStringLiteral("s/%1.html").arg(index)] = QByteArray::number(index);
        MachineAtlasCopy copy(atlasOn("m"), machine.call(), quick);
        QTRY_COMPARE(copy.status(), Status::Current);
        QCOMPARE(machine.count("fs.read_bundle"), 15);
        QCOMPARE(machine.mostWaiting, 4);
        QCOMPARE(copy.copiedFiles(), 901);
        QCOMPARE(contents(copy.folder() + "/s/899.html"), QByteArray("899"));
    }

    void aBundleThatKeepsChangingKeepsTheOldCopy() {
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("Good")}, {"a.html", "0"}};
        MachineAtlasCopy copy(atlasOn("m"), machine.call(), quick);
        QTRY_COMPARE(copy.status(), Status::Current);
        const auto copied = copy.copiedAt();
        int edits = 0;
        machine.before = [&](const QString& type) {
            if (type == "fs.read_bundle")
                machine.files["a.html"] = QByteArray::number(++edits);
        };
        machine.files["a.html"] = "changed";
        machine.files["atlas.json"] = manifest("Half");
        copy.noteChanged();
        QTRY_COMPARE(copy.status(), Status::Unsettled);
        // The first try and three more.
        QCOMPARE(machine.count("fs.list_bundle"), 5);
        QVERIFY(copy.problem().contains("build box"));
        QCOMPARE(contents(copy.folder() + "/a.html"), QByteArray("0"));
        QCOMPARE(copy.served().title, "Good");
        QCOMPARE(copy.copiedAt(), copied);

        machine.before = {};
        copy.noteChanged();
        QTRY_COMPARE(copy.status(), Status::Current);
        QCOMPARE(copy.served().title, "Half");
        QVERIFY(copy.problem().isEmpty());
    }

    // The answer must be the bytes that were listed, whatever the machine says.
    void bytesThatDoNotMatchTheListingAreNotInstalled_data() {
        QTest::addColumn<QString>("name");
        QTest::newRow("small") << "a.html";
        QTest::newRow("large") << "big.png";
    }
    void bytesThatDoNotMatchTheListingAreNotInstalled() {
        QFETCH(QString, name);
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("App")},
                         {"a.html", "aaaa"},
                         {"big.png", QByteArray(700'000, 'p')}};
        machine.altered = [&name](const QString& read, const QByteArray& bytes) {
            return read == name ? QByteArray(bytes.size(), 'x') : bytes;
        };
        MachineAtlasCopy copy(atlasOn("m"), machine.call(), quick);
        QTRY_COMPARE(copy.status(), Status::Unsettled);
        QVERIFY(!copy.ready());
        QVERIFY(QDir(copy.folder()).isEmpty());
        QVERIFY(QDir(copy.folder() + "/../arriving").isEmpty());
        machine.altered = {};
        copy.refresh();
        QTRY_COMPARE(copy.status(), Status::Current);
    }

    // Windows removes no open file, so an update that ends has to close the ones it was reading.
    void anUpdateThatEndsInALargeFileLeavesNothing_data() {
        QTest::addColumn<QString>("end");
        QTest::newRow("connection lost") << "lost";
        QTest::newRow("machine refuses") << "refused";
        QTest::newRow("tab closed") << "closed";
    }
    void anUpdateThatEndsInALargeFileLeavesNothing() {
        QFETCH(QString, end);
        FakeMachine machine;
        const QByteArray large = QByteArray(600'000, 'p') + QByteArray(600'000, 'q');
        machine.files = {{"atlas.json", manifest("App")}, {"big.png", large}};
        const auto secondPart = [](const QString& type, const QJsonObject& payload) {
            return type == "fs.read_part" && payload.value("offset").toInteger() == 512 * 1024;
        };
        // big.png waits for its second part, and other.png for its first.
        const bool refused = end == "refused";
        if (refused)
            machine.files["other.png"] = QByteArray(600'000, 'o');
        machine.held = [&](const QString& type, const QJsonObject& payload) {
            return secondPart(type, payload) ||
                   payload.value("path").toString().endsWith("/other.png");
        };
        auto copy = std::make_unique<MachineAtlasCopy>(atlasOn("m"), machine.call(), quick);
        QTRY_COMPARE(machine.late.size(), refused ? 2 : 1);
        const QString folder = QDir::cleanPath(copy->folder() + "/..");
        const auto arriving = [&folder] {
            return QDir(folder + "/arriving").entryList(QDir::Files).size();
        };
        QVERIFY(arriving() > 0);
        const auto lateAnswer = [&machine] {
            machine.late.last()(
                {{"ok", true},
                 {"size", 1'200'000},
                 {"revision", "r1"},
                 {"content_base64", QString::fromLatin1(QByteArray(512 * 1024, 'x').toBase64())}},
                {});
        };

        if (end == "closed") {
            copy.reset();
            QVERIFY(!QFileInfo::exists(folder));
            lateAnswer();
            QVERIFY(!QFileInfo::exists(folder));
            return;
        }
        if (refused) {
            machine.late.first()({{"ok", false}, {"error_code", "permission_denied"}}, "Refused.");
            QCOMPARE(copy->status(), Status::Failed);
        } else {
            copy->setConnected(false);
            QCOMPARE(copy->status(), Status::Offline);
        }
        QCOMPARE(arriving(), 0);

        // The late answer comes while the next update has the same file open again.
        bool given = false;
        machine.held = [&](const QString& type, const QJsonObject& payload) {
            if (!given && secondPart(type, payload)) {
                given = true;
                lateAnswer();
            }
            return false;
        };
        if (refused)
            copy->refresh();
        else
            copy->setConnected(true);
        QTRY_COMPARE(copy->status(), Status::Current);
        QVERIFY(given);
        QCOMPARE(contents(copy->folder() + "/big.png"), large);
        QCOMPARE(arriving(), 0);
    }

    void aBundleThatIsGoneIsLeftAsItWas() {
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("App")}, {"a.html", "a"}};
        const auto all = machine.files;
        MachineAtlasCopy copy(atlasOn("m"), machine.call(), quick);
        QTRY_COMPARE(copy.status(), Status::Current);
        machine.files.clear();
        copy.noteChanged();
        QTRY_COMPARE(copy.status(), Status::Gone);
        QCOMPARE(copy.served().title, "App");
        QCOMPARE(contents(copy.folder() + "/a.html"), QByteArray("a"));

        // Without its manifest a bundle is as good as gone.
        machine.files = {{"a.html", "b"}};
        copy.noteChanged();
        QTRY_VERIFY(machine.count("fs.list_bundle") >= 9);
        QTRY_COMPARE(copy.status(), Status::Gone);
        QCOMPARE(contents(copy.folder() + "/a.html"), QByteArray("a"));

        // A branch switch brings it back.
        machine.files = all;
        copy.noteChanged();
        QTRY_COMPARE(copy.status(), Status::Current);
    }

    void aManifestReplacedByRenameIsWaitedFor() {
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("App")}};
        machine.before = [&machine](const QString&) {
            if (machine.count("fs.list_bundle") == 1)
                machine.files = {{"atlas.json.tmp", manifest("App")}};
            else
                machine.files = {{"atlas.json", manifest("Next")}};
        };
        MachineAtlasCopy copy(atlasOn("m"), machine.call(), quick);
        QTRY_COMPARE(copy.status(), Status::Current);
        QCOMPARE(copy.served().title, "Next");
        QCOMPARE(machine.count("fs.list_bundle"), 2);
    }

    void refusalsAreShownAndAreNotRetried() {
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("App")}};
        machine.refusal = [](const QString&) { return QJsonObject{{"error_code", "too_large"}}; };
        MachineAtlasCopy copy(atlasOn("m"), machine.call(), quick);
        QTRY_COMPARE(copy.status(), Status::Failed);
        QCOMPARE(copy.problem(), "The machine said too_large.");
        QCOMPARE(machine.requests.size(), 1);

        // What the machine lists is checked here too.
        machine.refusal = {};
        machine.files["ATLAS.JSON"] = "{}";
        copy.refresh();
        QTRY_VERIFY(copy.status() == Status::Failed && machine.requests.size() == 2);
        QVERIFY(copy.problem().contains("ATLAS.JSON"));
        QVERIFY(QDir(copy.folder()).isEmpty());
        machine.files.erase("ATLAS.JSON");
        machine.files["../../escaped"] = "x";
        copy.refresh();
        QTRY_VERIFY(copy.status() == Status::Failed && machine.requests.size() == 3);
        QVERIFY(QDir(copy.folder()).isEmpty());
    }

    void aManifestThatIsNotValidIsSaid() {
        FakeMachine machine;
        machine.files = {{"atlas.json", "not json"}};
        MachineAtlasCopy copy(atlasOn("m"), machine.call(), quick);
        QTRY_COMPARE(copy.status(), Status::Current);
        QVERIFY(copy.served().path.isEmpty());
        QVERIFY(!copy.problem().isEmpty());
        machine.files["atlas.json"] = manifest("Fixed");
        copy.noteChanged();
        QTRY_COMPARE(copy.served().title, "Fixed");
        QVERIFY(copy.problem().isEmpty());
    }

    void aLostConnectionKeepsTheCopyAndCatchesUp() {
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("App")}, {"a.html", "a"}};
        MachineAtlasCopy copy(atlasOn("m"), machine.call(), quick);
        QTRY_COMPARE(copy.status(), Status::Current);
        // Lost in the middle of an update: no answer comes.
        machine.silent = true;
        machine.files["a.html"] = "later";
        copy.refresh();
        QCOMPARE(copy.status(), Status::Copying);
        copy.setConnected(false);
        QCOMPARE(copy.status(), Status::Offline);
        QVERIFY(copy.problem().contains("build box"));
        QVERIFY(copy.ready());
        QCOMPARE(contents(copy.folder() + "/a.html"), QByteArray("a"));
        const auto asked = machine.requests.size();
        copy.noteChanged();
        copy.refresh();
        QTest::qWait(60);
        QCOMPARE(machine.requests.size(), asked);

        machine.silent = false;
        copy.setConnected(true);
        QTRY_COMPARE(copy.status(), Status::Current);
        QCOMPARE(contents(copy.folder() + "/a.html"), QByteArray("later"));
    }

    void aNoticeDuringAnUpdateIsNotLost() {
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("App")}, {"a.html", "a"}, {"b.html", "b"}};
        MachineAtlasCopy copy(atlasOn("m"), machine.call(), quick);
        // b.html changes after the listing and after it was read.
        bool changed = false;
        connect(&copy, &MachineAtlasCopy::changed, this, [&] {
            if (!changed && copy.copiedFiles() == 3) {
                changed = true;
                machine.files["b.html"] = "late";
                copy.noteChanged();
            }
        });
        QTRY_COMPARE(contents(copy.folder() + "/b.html"), QByteArray("late"));
        QCOMPARE(machine.count("fs.list_bundle"), 2);
    }

    // --- Pictures of the library -------------------------------------------------------------

    // The first screen's picture is read from this disk, and the machine writes its address.
    void aPictureComesOnlyFromTheCopy_data() {
        QTest::addColumn<QString>("url");
        QTest::addColumn<bool>("drawn");
        QTest::newRow("in the copy") << "shots/home.png" << true;
        QTest::newRow("from the top") << "/shots/home.png" << true;
        QTest::newRow("back into the copy") << "shots/../shots/home.png" << true;
        QTest::newRow("above") << "../../../@/outside.png" << false;
        QTest::newRow("above, encoded") << "%2e%2e/%2e%2e/%2e%2e/@/outside.png" << false;
        QTest::newRow("above, from the top") << "/../../../@/outside.png" << false;
        QTest::newRow("absolute, encoded") << "/%2F#/outside.png" << false;
        QTest::newRow("file address") << "file:///#/outside.png" << false;
        QTest::newRow("not listed") << "shots/other.png" << false;
        QTest::newRow("vector") << "shots/names-another.svg" << false;
        QTest::newRow("vector, other name") << "shots/names-another.png" << false;
    }
    void aPictureComesOnlyFromTheCopy() {
        QFETCH(QString, url);
        QFETCH(bool, drawn);
        const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        QVERIFY(QDir().mkpath(cache));
        QTemporaryDir here(cache + "/here-XXXXXX"); // Beside the copies, so "../" reaches it.
        QImage red(80, 60, QImage::Format_RGB32);
        red.fill(Qt::red);
        const auto outside = here.filePath("outside.png");
        QVERIFY(red.save(outside));
        const QByteArray svg = "<svg xmlns='http://www.w3.org/2000/svg' "
                               "xmlns:xlink='http://www.w3.org/1999/xlink' width='80' height='60'>"
                               "<image width='80' height='60' xlink:href='" +
                               outside.toUtf8() + "'/></svg>";
        url.replace('@', QFileInfo(here.path()).fileName());
        url.replace('#', here.path().mid(1));

        const QJsonObject screen{{"id", "a"}, {"title", "A"}, {"url", url}};
        const QJsonObject atlas{{"version", 1},
                                {"title", "App"},
                                {"screens", QJsonArray{screen}},
                                {"flows", QJsonArray{}}};
        FakeMachine machine;
        machine.files = {{"atlas.json", QJsonDocument(atlas).toJson()},
                         {"shots/home.png", contents(outside)},
                         {"shots/names-another.svg", svg},
                         {"shots/names-another.png", svg}};
        MachineAtlasCopy copy(atlasOn("m"), machine.call(), quick);
        QTRY_COMPARE(copy.status(), Status::Current);
        QCOMPARE(copy.served().screens.size(), 1);
        const auto path = copy.served().screens.constFirst().localPath;
        QVERIFY(path.isEmpty() || path.startsWith(copy.served().directory + u'/'));
        QVERIFY(!faifocode::AtlasThumbnailCache::cacheKey(copy.served()).contains("outside"));

        faifocode::AtlasThumbnailCache thumbnails;
        QSignalSpy ready(&thumbnails, &faifocode::AtlasThumbnailCache::thumbnailReady);
        (void)thumbnails.request(copy.served(), faifocode::AtlasThumbnailCache::Origin::Machine);
        QTRY_COMPARE(ready.size(), 1);
        const auto picture = ready.constFirst().at(1).value<QImage>();
        QCOMPARE(picture.pixelColor(picture.rect().center()) == QColor(Qt::red), drawn);
    }

    // --- Shared copies -----------------------------------------------------------------------

    void viewsShareOneCopyAndTheLastOneRemovesIt() {
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("App")}};
        MachineAtlasCopies copies;
        copies.setRoute("m", machine.call());
        copies.setConnected("m", true);
        auto first = copies.open(atlasOn("m"));
        auto second = copies.open(atlasOn("m"));
        QCOMPARE(first.get(), second.get());
        // The same path on another machine is another bundle.
        const auto other = copies.open(atlasOn("n"));
        QVERIFY(other != first);
        QCOMPARE(other->status(), Status::Offline);
        QTRY_COMPARE(first->status(), Status::Current);
        const QString folder = first->folder();
        first.reset();
        QVERIFY(copies.find(atlasOn("m").atlasId()));
        const QPointer<MachineAtlasCopy> watched(second.get());
        second.reset();
        QVERIFY(!copies.find(atlasOn("m").atlasId()));
        QTRY_VERIFY(!watched);
        QVERIFY(!QFileInfo::exists(folder));
    }

    void whatIsWatchedStaysWithinTheLimits() {
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("App")}, {"a/b/one.html", "1"}, {"two.html", "2"}};
        MachineAtlasCopies copies;
        copies.setRoute("m", machine.call());
        copies.setConnected("m", true);
        QSignalSpy watch(&copies, &MachineAtlasCopies::watchChanged);
        const auto inside = copies.open(atlasOn("m"));
        const auto outside = copies.open(atlasOn("m", "/srv/zother/x.ketatlas"));
        QCOMPARE(watch.size(), 2);
        QTRY_VERIFY(inside->status() == Status::Current && outside->status() == Status::Current);
        QCOMPARE(watch.size(), 4);

        auto set = copies.watchSet("m", "/srv/repo", true, 100, 100);
        QCOMPARE(set.directories.size(), 6);
        QCOMPARE(set.files.size(), 6);
        QVERIFY(set.directories.contains(bundlePath + "/a/b"));
        QVERIFY(set.files.contains(bundlePath + "/a/b/one.html"));
        QVERIFY(inside->followed() && outside->followed());

        // Only the first fits: the other one is outside the window's checkout.
        set = copies.watchSet("m", "/srv/repo", true, 100, 4);
        QCOMPARE(set.files.size(), 3);
        QVERIFY(inside->followed());
        QVERIFY(!outside->followed());

        // Neither fits: Git reports what is in the checkout.
        set = copies.watchSet("m", "/srv/repo", true, 100, 2);
        QVERIFY(set.files.isEmpty() && set.directories.isEmpty());
        QVERIFY(inside->followed());
        const auto asked = machine.count("fs.list_bundle");
        copies.noteGitChanged("m", "/srv/repo");
        QTRY_COMPARE(machine.count("fs.list_bundle"), asked + 1);
        QTRY_COMPARE(inside->status(), Status::Current);

        // A path beside the bundle with the same beginning is not in it.
        copies.noteChanged("m", bundlePath + "-old/atlas.json");
        copies.noteChanged("n", bundlePath + "/atlas.json");
        QTest::qWait(250);
        QCOMPARE(machine.count("fs.list_bundle"), asked + 1);
        copies.noteChanged("m", bundlePath + "/two.html");
        QTRY_COMPARE(machine.count("fs.list_bundle"), asked + 2);

        std::ignore = copies.watchSet("m", "/srv/repo", false, 100, 100);
        QVERIFY(!inside->followed());

        // Followed again, they catch up with what was not reported meanwhile.
        machine.files["two.html"] = "changed meanwhile";
        QTest::qWait(250);
        QCOMPARE(machine.count("fs.list_bundle"), asked + 2);
        std::ignore = copies.watchSet("m", "/srv/repo", true, 100, 100);
        QVERIFY(inside->followed() && outside->followed());
        QTRY_COMPARE(machine.count("fs.list_bundle"), asked + 4);
        QTRY_COMPARE(contents(inside->folder() + "/two.html"), QByteArray("changed meanwhile"));
    }

    void aFolderWithoutFilesIsWatchedForItsFirst() {
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("App")}};
        machine.emptyFolders = {"screens/later", "../outside", "/etc", ".git"};
        MachineAtlasCopies copies;
        copies.setRoute("m", machine.call());
        copies.setConnected("m", true);
        QSignalSpy watch(&copies, &MachineAtlasCopies::watchChanged);
        const auto copy = copies.open(atlasOn("m"));
        QTRY_COMPARE(copy->status(), Status::Current);
        const auto folders = [&copies] {
            return copies.watchSet("m", "/srv/repo", true, 100, 100).directories;
        };
        QCOMPARE(folders(),
                 (QStringList{bundlePath, bundlePath + "/screens", bundlePath + "/screens/later"}));
        QVERIFY(copy->followed());

        // Only the folder reports it: a bundle that is followed ignores the Git notice.
        machine.files["screens/later/first.html"] = "first";
        machine.emptyFolders.clear();
        copies.noteChanged("m", bundlePath + "/screens/later");
        QTRY_COMPARE(contents(copy->folder() + "/screens/later/first.html"), QByteArray("first"));

        // A new folder without files changes what is watched too.
        watch.clear();
        machine.emptyFolders = {"notes"};
        copies.noteChanged("m", bundlePath);
        QTRY_COMPARE(watch.size(), 1);
        QVERIFY(folders().contains(bundlePath + "/notes"));
        // They count towards the limit.
        QVERIFY(copies.watchSet("m", "/srv/repo", true, 3, 100).directories.isEmpty());
    }

    // --- Listing -----------------------------------------------------------------------------

    void onlyBundlesInsideTheWorktreeAreListed() {
        const auto entry = [](const QString& path) {
            return QJsonObject{
                {"path", path},
                {"title", "App"},
                {"description", "What it does"},
                {"screens", 3},
                {"flow_count", 1},
                {"flows", QJsonArray{QJsonObject{{"id", "f"}, {"title", "Flow"}, {"screens", 2}}}},
                {"size", 10},
                {"modified", 20}};
        };
        const auto found = faifocode::machine_atlas::bundles(
            {{"bundles",
              QJsonArray{entry("design/app.ketatlas/atlas.json"),
                         entry("../out.ketatlas/atlas.json"), entry("/etc/x.ketatlas/atlas.json"),
                         entry("design/app.ketatlas"), entry("")}}},
            "/srv/repo", "m", "build box");
        QCOMPARE(found.size(), 1);
        const auto& atlas = found.constFirst();
        QCOMPARE(atlas.directory, bundlePath);
        QCOMPARE(atlas.path, bundlePath + "/atlas.json");
        QCOMPARE(atlas.screenCount, 3);
        QCOMPARE(atlas.flows.constFirst().screenCount, 2);
        QVERIFY(atlas.onMachine());
        QVERIFY(atlas.atlasId() != atlas.path);
    }

    void theIndexAsksTheMachineAndKeepsItsListOnAnError() {
        // A folder with this path here must not be looked at.
        QTemporaryDir here;
        QVERIFY(put(here.filePath("local.ketatlas/atlas.json"), manifest("Here")));
        AtlasIndex index;
        QList<AtlasIndex::Found> asked;
        index.setMachine("build box", [&asked](const QString&, const AtlasIndex::Found& found) {
            asked.append(found);
        });
        QSignalSpy changed(&index, &AtlasIndex::changed);
        index.setRoot(here.path());
        QTRY_COMPARE(asked.size(), 1);
        QCOMPARE(changed.size(), 1); // The list of the folder before is gone at once.
        changed.clear();
        QVERIFY(index.isIndexing());
        QVERIFY(!index.isLoaded());
        asked.takeFirst()({atlasOn("m")}, {}, false);
        QCOMPARE(changed.size(), 1);
        QVERIFY(index.isLoaded());
        QCOMPARE(index.manifests().size(), 1);

        index.refresh();
        QTRY_COMPARE(asked.size(), 1);
        asked.takeFirst()({}, "The connection was lost.", false);
        QCOMPARE(index.error(), "The connection was lost.");
        QCOMPARE(index.manifests().size(), 1);
        QVERIFY(index.manifests().constFirst().title != "Here");

        // An answer for the worktree the window has left is dropped.
        index.refresh();
        QTRY_COMPARE(asked.size(), 1);
        const auto late = asked.takeFirst();
        index.setRoot("/srv/other");
        late({atlasOn("m"), atlasOn("m", "/srv/repo/b.ketatlas")}, {}, false);
        QVERIFY(index.manifests().isEmpty());
        QTRY_COMPARE(asked.size(), 1);
        asked.takeFirst()({}, {}, false);
        QVERIFY(index.isLoaded() && index.error().isEmpty());
        QVERIFY(index.manifests().isEmpty());
    }

    void aListThatIsNotCompleteSaysSo() {
        AtlasIndex index;
        QVector<AtlasDescriptor> listed{atlasOn("m")};
        listed.first().relativePath = "design/app.ketatlas/atlas.json";
        bool partial = true;
        index.setMachine("build box", [&](const QString&, const AtlasIndex::Found& found) {
            found(listed, {}, partial);
        });
        faifocode::AtlasTab library(&index);
        faifocode::AtlasConversationPanel panel(&index);
        const auto text = [](const QWidget& in, const char* name) {
            const auto* label = in.findChild<QLabel*>(name);
            return label != nullptr && !label->isHidden() ? label->text() : QString{};
        };
        const QString notAll = "Not all Atlases in this worktree on build box are listed.";
        index.setRoot("/srv/repo");
        QTRY_VERIFY(index.isPartial());
        QVERIFY(text(library, "atlasCount").contains("Not all"));
        QCOMPARE(text(library, "atlasLibraryFootnote"), notAll);
        QTRY_COMPARE(text(panel, "conversationAtlasPartial"), notAll);

        // Also when none of those it did list is shown.
        const auto one = std::exchange(listed, {});
        index.refresh();
        QTRY_COMPARE(text(library, "atlasEmptyState"), notAll);
        QCOMPARE(text(library, "atlasEmptyTitle"), "This list is not complete.");
        QTRY_COMPARE(text(panel, "conversationAtlasPartial"), notAll);

        // The same bundles without the cut are a change of their own.
        listed = one;
        index.refresh();
        QTRY_COMPARE(text(library, "atlasLibraryFootnote"), notAll);
        partial = false;
        index.refresh();
        QTRY_VERIFY(!index.isPartial());
        QCOMPARE(text(library, "atlasCount"), "1 Atlases");
        QVERIFY(text(library, "atlasLibraryFootnote").startsWith("Bundles in this worktree"));
        QTRY_VERIFY(text(panel, "conversationAtlasPartial").isEmpty());
    }

    // Qt reads a label's or tooltip's text as HTML when it looks like it, and an <img> in it names
    // a file of this computer.
    void whatABundleSaysIsNotReadAsHtml() {
        QTemporaryDir here;
        QImage red(60, 60, QImage::Format_RGB32);
        red.fill(Qt::red);
        const auto outside = here.filePath("outside.png");
        QVERIFY(red.save(outside));
        const auto hasRed = [](QWidget& widget) {
            const auto image = widget.grab().toImage();
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixelColor(x, y) == QColor(Qt::red))
                        return true;
            return false;
        };
        const auto drawsRed = [&hasRed](const QString& text) { // As a tooltip draws it.
            QLabel tip(text);
            tip.adjustSize();
            return hasRed(tip);
        };
        const QString picture = QStringLiteral("<img src='%1'>").arg(outside);
        QVERIFY(drawsRed(picture)); // Qt does so by itself.

        AtlasDescriptor atlas = atlasOn("m", "/srv/repo/" + picture + ".ketatlas");
        atlas.title = picture + " title";
        atlas.relativePath = picture + ".ketatlas/atlas.json";
        QVector<AtlasDescriptor> listed{atlas};
        QString error;
        AtlasIndex index;
        index.setMachine(picture + " box", [&](const QString&, const AtlasIndex::Found& found) {
            found(listed, error, error.isEmpty());
        });
        faifocode::AtlasTab library(&index);
        faifocode::AtlasConversationPanel panel(&index);
        for (QWidget* view : {static_cast<QWidget*>(&library), static_cast<QWidget*>(&panel)}) {
            view->resize(700, 600);
            view->show();
        }
        const auto labels = [&picture](const QWidget& in) { // How many show it; -1 for as HTML.
            int count = 0;
            for (const auto* label : in.findChildren<QLabel*>()) {
                if (!label->text().contains(picture))
                    continue;
                if (label->textFormat() != Qt::PlainText)
                    return -1;
                ++count;
            }
            return count;
        };
        const QString root = "/srv/" + picture;
        index.setRoot(root);
        QTRY_COMPARE(labels(panel), 3); // The title, the path, and that some are missing.
        QVERIFY(labels(library) > 0);
        QVERIFY(!hasRed(panel));
        QVERIFY(!hasRed(library));
        const auto shown = [](const QString& tip) {
            return QTextDocumentFragment::fromHtml(tip).toPlainText();
        };
        const auto* grid = library.findChild<QListWidget*>("atlasGrid");
        QCOMPARE(grid->count(), 1);
        QVERIFY(!drawsRed(grid->item(0)->toolTip()));
        QCOMPARE(shown(grid->item(0)->toolTip()), atlas.title + u'\n' + atlas.path);
        const auto scope = library.findChild<QLabel*>("atlasScope")->toolTip();
        QVERIFY(!drawsRed(scope));
        QCOMPARE(shown(scope), root);
        QCOMPARE(faifocode::literalText("/srv/a & b"), "/srv/a & b");

        // What the machine answers instead of the list of another worktree.
        listed.clear();
        error = picture + " failed";
        index.setRoot("/srv/other");
        QTRY_COMPARE(index.error(), error);
        QTRY_COMPARE(labels(panel), 1);
        QVERIFY(labels(library) > 0);
        QVERIFY(!hasRed(panel));
        QVERIFY(!hasRed(library));

        // And the page of an Atlas that is being opened.
        library.openAtlas(atlas);
        auto* status = library.findChild<QLabel*>("atlasStatus");
        QCOMPARE(status->textFormat(), Qt::PlainText);
        QVERIFY(!hasRed(library));
    }

    void aResultCardIsDrawnAtOnceAndToldLater() {
        QList<faifocode::MachineAtlasResults::Answer> asked;
        faifocode::MachineAtlasResults results(
            [&asked](const QString&, const QString&, const auto& answer) { asked.append(answer); });
        QSignalSpy changed(&results, &faifocode::MachineAtlasResults::changed);
        const auto path = bundlePath + "/atlas.json";
        QVERIFY(results.result(path, "/srv/repo").atlas.path.isEmpty());
        (void)results.result(path, "/srv/repo");
        QCOMPARE(asked.size(), 1);
        asked.takeFirst()(atlasOn("m"), {});
        QTRY_COMPARE(changed.size(), 1);
        QCOMPARE(results.result(path, "/srv/repo").atlas.title, "App");
        QVERIFY(asked.isEmpty());

        // Known results stay while they are read again.
        results.invalidate();
        QCOMPARE(results.result(path, "/srv/repo").atlas.title, "App");
        QCOMPARE(asked.size(), 1);
        asked.takeFirst()({}, "It was removed.");
        QTRY_COMPARE(results.result(path, "/srv/repo").error, "It was removed.");
        QVERIFY(asked.isEmpty());
        QTest::qWait(faifocode::MachineAtlasResults::retryMs + 50);
        (void)results.result(path, "/srv/repo");
        QCOMPARE(asked.size(), 1);
    }

    // --- Browser viewer ----------------------------------------------------------------------

    void theBrowserViewerServesTheCopyWithoutItsRenderer() {
#ifndef Q_OS_UNIX
        QSKIP("The fake CLI fixture uses a Unix shell.");
#else
        QTemporaryDir root;
        const auto cli = root.filePath("fake-atlas");
        QVERIFY(put(cli, contents(QFINDTESTDATA("fixtures/fake-atlas-managed.sh"))));
        QVERIFY(QFile::setPermissions(cli, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                               QFileDevice::ExeOwner));
        qputenv("FAIFOCODE_KETATLAS_CLI", cli.toUtf8());
        qputenv("FAIFOCODE_ATLAS_FIXTURE_RECORD", root.path().toUtf8());
        const auto restore = qScopeGuard([] {
            qunsetenv("FAIFOCODE_KETATLAS_CLI");
            qunsetenv("FAIFOCODE_ATLAS_FIXTURE_RECORD");
        });
        FakeMachine machine;
        machine.files = {{"atlas.json", manifest("App")},
                         {"atlas.renderer.json", R"({"version":1,"command":["/bin/false"]})"}};
        auto* copies = MachineAtlasCopies::instance();
        copies->setRoute("viewer", machine.call());
        copies->setConnected("viewer", true);
        const auto atlas = atlasOn("viewer");
        QWidget window;
        window.show();
        faifocode::ManagedAtlasViewers viewers;
        viewers.open(atlas, &window);
        QCOMPARE(viewers.viewers().size(), 1);
        QTRY_COMPARE(viewers.runningCount(), 1);
        QVERIFY(!window.findChild<QObject*>("atlasRendererPermission"));
        QTRY_VERIFY(!contents(root.filePath("argv")).isEmpty());
        const auto arguments = contents(root.filePath("argv")).split('\n');
        QVERIFY(arguments.contains("--read-only"));
        QVERIFY(!arguments.contains("--renderer"));
        const auto copy = copies->find(atlas.atlasId());
        QVERIFY(copy);
        QVERIFY(contents(root.filePath("argv")).contains(copy->folder().toUtf8()));
        QVERIFY(!contents(root.filePath("argv")).contains("/srv/repo"));

        // The machine is gone: the viewer goes on with what was copied.
        copies->setConnected("viewer", false);
        QCOMPARE(viewers.runningCount(), 1);
        // The same path on this computer is not this viewer.
        viewers.stop(atlas.path);
        QCOMPARE(viewers.runningCount(), 1);
        viewers.stop(atlas.atlasId());
        QTRY_VERIFY(viewers.viewers().isEmpty());

        // Without a connection and without a copy there is nothing to show.
        const auto other = atlasOn("viewer", "/srv/repo/other.ketatlas");
        viewers.open(other, &window);
        QTRY_VERIFY(viewers.viewers().isEmpty());
        QVERIFY(viewers.errorFor(other.atlasId()).contains("build box"));
#endif
    }
};

QTEST_MAIN(MachineAtlasTest)
#include "MachineAtlasTest.moc"
