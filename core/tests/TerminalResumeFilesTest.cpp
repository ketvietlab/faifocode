// The files of Resume (#613): who can read them, their limits, and what happens to damaged ones.
#include "terminal_app/resume/ResumeFiles.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

#include <sys/stat.h>

namespace faifocode {
namespace {

using Result = ResumeFiles::Result;

mode_t modeOf(const QString& path) {
    struct stat status{};
    return stat(QFile::encodeName(path).constData(), &status) == 0 ? status.st_mode & 0777 : 0;
}

void put(const QString& path, const QByteArray& content) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(content);
}

TerminalArrangement arrangementOf(const QStringList& ids) {
    TerminalWindowLayout window;
    for (const QString& id : ids)
        window.tabs.append(
            {TerminalPaneTree({QStringLiteral("/tmp"), QStringLiteral("standard"), id}), {}});
    TerminalArrangement arrangement;
    arrangement.windows.append(window);
    return arrangement;
}

QStringList idsOf(TerminalArrangement arrangement) {
    QStringList ids;
    arrangement.changePanes([&](const TerminalPaneSpec& pane) { ids.append(pane.savedText); });
    return ids;
}

} // namespace

class TerminalResumeFilesTest final : public QObject {
    Q_OBJECT

  private slots:
    void init() {
        parent_ = std::make_unique<QTemporaryDir>();
        QVERIFY(parent_->isValid());
        folder_ = parent_->filePath(QStringLiteral("data/resume"));
        files_ = std::make_unique<ResumeFiles>(folder_);
    }

    void onlyTheUserCanReadThem() {
        const mode_t before = umask(0); // The files must not depend on it.
        const QString id = ResumeFiles::newId();
        const bool written = files_->writeText(id, {{QStringLiteral("text")}, {}}) &&
                             files_->writeLayout(ResumeFiles::layoutContent(arrangementOf({id})));
        files_->beginRestoring();
        umask(before);
        QVERIFY(written);
        QCOMPARE(modeOf(folder_), mode_t{0700});
        const QStringList names = QDir(folder_).entryList(QDir::Files);
        QCOMPARE(names.size(), 3);
        for (const QString& name : names)
            QCOMPARE(modeOf(folder_ + QLatin1Char('/') + name), mode_t{0600});

        // Someone made them readable: the next write closes them again.
        QCOMPARE(chmod(QFile::encodeName(folder_).constData(), 0755), 0);
        QCOMPARE(chmod(QFile::encodeName(textPath(id)).constData(), 0644), 0);
        QVERIFY(files_->writeText(id, {{QStringLiteral("more")}, {}}));
        QCOMPARE(modeOf(folder_), mode_t{0700});
        QCOMPARE(modeOf(textPath(id)), mode_t{0600});
    }

    void readsBackWhatItWrote() {
        const QStringList ids{ResumeFiles::newId(), ResumeFiles::newId()};
        const TerminalArrangement saved = arrangementOf(ids);
        QVERIFY(files_->writeLayout(ResumeFiles::layoutContent(saved)));
        const ResumeFiles::Layout layout = files_->readLayout();
        QCOMPARE(layout.result, Result::Read);
        QVERIFY(!layout.incomplete);
        QCOMPARE(layout.arrangement.toJson(), saved.toJson());

        const TerminalText text{{QStringLiteral("a \"b\" \\"), QString()},
                                {QJsonObject{{QStringLiteral("row"), 1}}}};
        QVERIFY(files_->writeText(ids.at(0), text));
        TerminalText read;
        QCOMPARE(files_->readText(ids.at(0), read), Result::Read);
        QCOMPARE(read.lines, text.lines);
        QCOMPARE(read.marks, text.marks);
        QCOMPARE(files_->readText(ids.at(1), read), Result::Missing);
    }

    void keepsTheOldFileWhenItCannotWrite() {
        const QString id = ResumeFiles::newId();
        QVERIFY(files_->writeText(id, {{QStringLiteral("old")}, {}}));
        QCOMPARE(chmod(QFile::encodeName(folder_).constData(), 0500), 0);
        const bool written = files_->writeText(id, {{QStringLiteral("new")}, {}});
        const bool removed = files_->removeText(id);
        QCOMPARE(chmod(QFile::encodeName(folder_).constData(), 0700), 0);
        QVERIFY(!written && !removed);
        TerminalText read;
        QCOMPARE(files_->readText(id, read), Result::Read);
        QCOMPARE(read.lines, QStringList{QStringLiteral("old")});
        QVERIFY(!files_->writeText(
            id, {{QString(ResumeFiles::maximumTextBytes + 2048, QLatin1Char('x'))}, {}}));
    }

    void leavesOutWhatItCannotUse_data() {
        QTest::addColumn<QByteArray>("content");
        QTest::addColumn<Result>("result");
        QTest::newRow("empty") << QByteArray() << Result::Damaged;
        QTest::newRow("cut") << ResumeFiles::layoutContent(arrangementOf({{}})).chopped(9)
                             << Result::Damaged;
        QTest::newRow("no version") << QByteArray(R"({"windows":[]})") << Result::Damaged;
        QTest::newRow("no windows")
            << QByteArray(R"({"version":1,"windows":[]})") << Result::Damaged;
        QTest::newRow("newer") << QByteArray(R"({"version":2})") << Result::Newer;
        QTest::newRow("too large") << ResumeFiles::layoutContent(arrangementOf({{}})) +
                                          QByteArray(ResumeFiles::maximumLayoutBytes, ' ')
                                   << Result::Damaged;
    }

    void leavesOutWhatItCannotUse() {
        QFETCH(QByteArray, content);
        QFETCH(Result, result);
        QCOMPARE(files_->readLayout().result, Result::Missing);
        QVERIFY(QDir().mkpath(folder_));
        put(folder_ + QStringLiteral("/windows.json"), content);
        QCOMPARE(files_->readLayout().result, result);
    }

    void leavesOutDamagedTexts() {
        const QString id = ResumeFiles::newId();
        QVERIFY(QDir().mkpath(folder_));
        TerminalText read;
        for (const QByteArray& content :
             {QByteArray("{"), QByteArray(R"({"version":1,"lines":"x"})"),
              QByteArray(R"({"version":2,"lines":[]})"),
              QByteArray(R"({"version":1,"lines":[]})") +
                  QByteArray(ResumeFiles::maximumTextBytes + 2048, ' ')}) {
            put(textPath(id), content);
            QCOMPARE(files_->readText(id, read), Result::Damaged);
        }
    }

    void neverLeavesItsFolder() {
        const QString victim = parent_->filePath(QStringLiteral("data/victim.json"));
        const QString id = ResumeFiles::newId();
        QVERIFY(files_->writeText(id, {{QStringLiteral("text")}, {}}));
        put(victim, R"({"version":1,"lines":["x"]})");
        TerminalText read;
        for (const QString& name :
             {QStringLiteral("../victim"), victim.chopped(5), QStringLiteral("windows"), QString(),
              id.toUpper(), QLatin1Char('{') + id + QLatin1Char('}')}) {
            QCOMPARE(files_->readText(name, read), Result::Missing);
            QVERIFY(!files_->writeText(name, {}));
            QVERIFY(files_->removeText(name));
        }
        QVERIFY(QFile::exists(victim));
        QVERIFY(QFile::exists(textPath(id)));

        // Of two panes with one text, the first has it.
        QVERIFY(files_->writeLayout(
            ResumeFiles::layoutContent(arrangementOf({QStringLiteral("../victim"), id, id}))));
        QCOMPARE(idsOf(files_->readLayout().arrangement), (QStringList{QString(), id, QString()}));
    }

    void cleansUpAfterACrash() {
        const QString kept = ResumeFiles::newId();
        QVERIFY(files_->writeText(kept, {{QStringLiteral("text")}, {}}));
        QVERIFY(files_->writeText(ResumeFiles::newId(), {{QStringLiteral("orphan")}, {}}));
        QVERIFY(files_->writeLayout(ResumeFiles::layoutContent(arrangementOf({kept}))));
        put(textPath(kept) + QStringLiteral(".aBcDeF"), "half written");
        put(folder_ + QStringLiteral("/.hidden"), "x");
        QVERIFY(files_->removeOthers({kept}));
        QCOMPARE(QDir(folder_).entryList(QDir::Files | QDir::Hidden, QDir::Name),
                 (QStringList{kept + QStringLiteral(".json"), QStringLiteral("windows.json")}));
        QVERIFY(files_->removeAll());
        QVERIFY(!QDir(folder_).exists());
        QVERIFY(files_->removeAll());
    }

    void sharesTheRoom() {
        QCOMPARE(ResumeFiles::textLimit(0), ResumeFiles::maximumTextBytes);
        QCOMPARE(ResumeFiles::textLimit(32), ResumeFiles::maximumTextBytes);
        QCOMPARE(ResumeFiles::textLimit(256) * 256, ResumeFiles::maximumTotalBytes);
    }

    void belongsToOneProcess() {
        QVERIFY(files_->lock());
        QVERIFY(files_->lock());
        ResumeFiles other(folder_);
        QVERIFY(!other.lock());
        files_.reset();
        QVERIFY(other.lock());
    }

  private:
    [[nodiscard]] QString textPath(const QString& id) const {
        return folder_ + QLatin1Char('/') + id + QStringLiteral(".json");
    }

    std::unique_ptr<QTemporaryDir> parent_;
    QString folder_;
    std::unique_ptr<ResumeFiles> files_;
};

} // namespace faifocode

Q_DECLARE_METATYPE(faifocode::ResumeFiles::Result)

QTEST_GUILESS_MAIN(faifocode::TerminalResumeFilesTest)
#include "TerminalResumeFilesTest.moc"
