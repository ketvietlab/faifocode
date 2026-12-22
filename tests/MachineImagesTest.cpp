#include "agent/MachineImages.h"
#include "agent/AgentMessageFormatter.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/McpToolResultMedia.h"
#include "app/MachineTranscriptLink.h"

#include <QBuffer>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QtTest>

using namespace faifocode;

namespace {

QByteArray encoded(const QColor& color, const char* format) {
    QImage image(8, 6, QImage::Format_RGB32);
    image.fill(color);
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, format);
    return buffer.data();
}

QJsonObject reply(const QByteArray& bytes) {
    return {{"ok", true},
            {"mime", "image/jpeg"},
            {"data", QString::fromLatin1(bytes.toBase64(QByteArray::Base64UrlEncoding |
                                                        QByteArray::OmitTrailingEquals))}};
}

QJsonObject refusal(const QString& code) { return {{"ok", false}, {"error_code", code}}; }

// Holds each read until the test answers it.
struct Machine final {
    struct Read {
        QJsonObject request;
        MachineImages::Reply reply;
    };
    QList<Read> reads;

    MachineImages::Reader reader() {
        return [this](const QJsonObject& request, const MachineImages::Reply& answer) {
            reads.append({request, answer});
        };
    }
};

bool redAt(const QUrl& file) {
    const QColor color = QImage(file.toLocalFile()).pixelColor(2, 2);
    return color.red() > 200 && color.blue() < 60;
}

// What the transcript's text area loads: the images its Markdown parser finds.
QStringList imagesIn(const QString& markdown) {
    QTextDocument document;
    document.setMarkdown(markdown);
    QStringList images;
    for (auto block = document.begin(); block.isValid(); block = block.next())
        for (auto it = block.begin(); !it.atEnd(); ++it)
            if (const auto format = it.fragment().charFormat(); format.isImageFormat())
                images.append(format.toImageFormat().name());
    return images;
}

QString pathSource(const QString& path) { return mcp_media::machineImageSource(path); }

} // namespace

// ADR 0144: images and links of a transcript whose conversation runs on another machine. This
// Mac holds a different picture at the same path throughout; it must never be the one shown.
class MachineImagesTest final : public QObject {
    Q_OBJECT

  private:
    QTemporaryDir disk_;
    QString root_;
    QString shot_;

  private slots:
    void initTestCase() {
        root_ = QDir::cleanPath(disk_.path());
        shot_ = root_ + "/shot.png";
        QFile local(shot_);
        QVERIFY(local.open(QIODevice::WriteOnly));
        QVERIFY(local.write(encoded(Qt::blue, "PNG")) > 0);
    }

    void aPathShowsTheMachinesFileNotTheOneHere() {
        Machine machine;
        MachineImages images;
        images.setReader(machine.reader());
        images.setScope("c1");
        images.setRoot(root_);
        QSignalSpy changed(&images, &MachineImages::changed);
        QVERIFY(images.image(pathSource(shot_)).loading());
        QVERIFY(machine.reads.isEmpty()); // never inside the caller, which draws a row
        QTRY_COMPARE(machine.reads.size(), 1);
        QCOMPARE(machine.reads.first().request, (QJsonObject{{"path", "shot.png"}}));
        QVERIFY(images.image(pathSource(shot_)).loading()); // asked once

        machine.reads.first().reply(reply(encoded(Qt::red, "JPEG")), {});
        QCOMPARE(changed.size(), 1);
        const auto shown = images.image(pathSource(shot_));
        QVERIFY2(shown.reason.isEmpty(), qPrintable(shown.reason));
        QVERIFY(shown.file.isLocalFile() && shown.file.toLocalFile() != shot_);
        QVERIFY(redAt(shown.file));
        QVERIFY(images.owns(shown.file));
        QVERIFY(!images.owns(QUrl::fromLocalFile(shot_)));
        QCOMPARE(images.name(shown.file), QStringLiteral("shot.png"));
        // Only this user can read what another machine sent.
        QVERIFY(!(QFile::permissions(shown.file.toLocalFile()) &
                  (QFileDevice::ReadGroup | QFileDevice::ReadOther)));
    }

    void refusedPathsAreNeverAsked() {
        Machine machine;
        MachineImages images;
        images.setReader(machine.reader());
        images.setScope("c1");
        images.setRoot("/srv/repo");
        for (const char* path : {"/etc/logo.png", "/srv/repository/a.png", "/srv/repo/../a.png",
                                 "../a.png", "~/a.png", "/srv/repo"})
            QVERIFY2(!images.image(pathSource(path)).reason.isEmpty(), path);
        // Relay does not name the worktree, so a full path cannot be placed inside it.
        images.setRoot({});
        QVERIFY(images.image(pathSource("/srv/repo/a.png")).reason.contains("SSH"));
        QVERIFY(images.image(pathSource("shots/a.png")).loading());
        QTRY_COMPARE(machine.reads.size(), 1);
        QCOMPARE(machine.reads.first().request, (QJsonObject{{"path", "shots/a.png"}}));
    }

    void damagedAndLargeImagesSayWhy_data() {
        QTest::addColumn<QJsonObject>("answer");
        QTest::addColumn<QString>("reason");
        const QByteArray whole = encoded(Qt::red, "JPEG");
        QTest::newRow("not an image") << reply("hello") << "damaged";
        QTest::newRow("cut short") << reply(whole.left(30)) << "damaged";
        QTest::newRow("svg") << reply("<svg xmlns='http://www.w3.org/2000/svg'/>") << "damaged";
        QTest::newRow("not base64") << QJsonObject{{"ok", true}, {"data", "*"}} << "damaged";
        QTest::newRow("empty") << QJsonObject{{"ok", true}} << "damaged";
        QTest::newRow("far over the bound") << reply(QByteArray(2 * 1024 * 1024, 'x')) << "damaged";
        QTest::newRow("oversized") << refusal("oversized") << "too large";
        QTest::newRow("missing") << refusal("missing") << "no longer exists";
        QTest::newRow("gone") << refusal("media_unavailable") << "cannot show";
        QTest::newRow("outside") << refusal("invalid_path") << "outside";
        QTest::newRow("moved over Relay") << refusal("context_upgrade_required") << "Relay";
        QTest::newRow("old engine") << refusal("unknown_operation") << "Update FaifoEngine";
    }
    void damagedAndLargeImagesSayWhy() {
        QFETCH(QJsonObject, answer);
        QFETCH(QString, reason);
        Machine machine;
        MachineImages images;
        images.setReader(machine.reader());
        images.setRoot(root_);
        QVERIFY(images.image(pathSource(shot_)).loading());
        QTRY_COMPARE(machine.reads.size(), 1);
        machine.reads.first().reply(answer, answer.value("error_code").toString());
        const auto shown = images.image(pathSource(shot_));
        QVERIFY(shown.file.isEmpty());
        QVERIFY2(shown.reason.contains(reason), qPrintable(shown.reason));
        // Asking again would get the same answer, so a reconnect does not.
        images.retry();
        QVERIFY(!images.image(pathSource(shot_)).loading());
    }

    void aLostConnectionRetriesWhenItIsBack() {
        Machine machine;
        MachineImages images;
        images.setReader(machine.reader());
        const QString source = QString(mcp_media::machineImagePrefix) + "media/" + QString(64, 'a');
        QVERIFY(images.image(source).loading());
        QTRY_COMPARE(machine.reads.size(), 1);
        QCOMPARE(machine.reads.first().request,
                 (QJsonObject{{"media_ref", "sha256:" + QString(64, 'a')}}));
        machine.reads.first().reply({}, "The connection was lost.");
        QCOMPARE(images.image(source).reason, QStringLiteral("The connection was lost."));
        QSignalSpy changed(&images, &MachineImages::changed);
        images.retry();
        QCOMPARE(changed.size(), 1);
        QVERIFY(images.image(source).loading());
        QTRY_COMPARE(machine.reads.size(), 2);
        machine.reads.last().reply(reply(encoded(Qt::red, "JPEG")), {});
        QVERIFY(redAt(images.image(source).file));
    }

    void aBusyMachineIsAskedAgain() {
        Machine machine;
        MachineImages images;
        images.setReader(machine.reader());
        images.setRoot(root_);
        QVERIFY(images.image(pathSource(shot_)).loading());
        QTRY_COMPARE(machine.reads.size(), 1);
        machine.reads.first().reply(refusal("busy"), "busy");
        QVERIFY(images.image(pathSource(shot_)).loading());
        QTRY_COMPARE_WITH_TIMEOUT(machine.reads.size(), 2, 10'000);
        machine.reads.last().reply(reply(encoded(Qt::red, "JPEG")), {});
        QVERIFY(redAt(images.image(pathSource(shot_)).file));
    }

    void anotherConversationNeverGetsTheOldAnswer() {
        Machine machine;
        MachineImages images;
        images.setReader(machine.reader());
        images.setScope("c1");
        images.setRoot(root_);
        QVERIFY(images.image(pathSource(shot_)).loading());
        QTRY_COMPARE(machine.reads.size(), 1);
        images.setScope("c2");
        QVERIFY(images.image(pathSource(shot_)).loading());
        machine.reads.first().reply(reply(encoded(Qt::red, "JPEG")), {});
        QVERIFY(images.image(pathSource(shot_)).loading());
        // The same path in another worktree is another file.
        QTRY_COMPARE(machine.reads.size(), 2);
        images.setRoot("/srv/other");
        machine.reads.last().reply(reply(encoded(Qt::red, "JPEG")), {});
        QVERIFY(!images.image(pathSource(shot_)).reason.isEmpty());
    }

    void readsAreBounded() {
        Machine machine;
        MachineImages images;
        images.setReader(machine.reader());
        images.setRoot("/srv/repo");
        for (int index = 0; index < 12; ++index)
            QVERIFY(images.image(pathSource(QString("%1.png").arg(index))).loading());
        QTRY_COMPARE(machine.reads.size(), MachineImages::maximumReads);
        QTest::qWait(20);
        QCOMPARE(machine.reads.size(), MachineImages::maximumReads);
        machine.reads.first().reply(refusal("missing"), "missing");
        QCOMPARE(machine.reads.size(), MachineImages::maximumReads + 1);
    }

    // Rows built for another machine name its files and never one of this disk.
    void rowsOfAnotherMachineNameNoLocalFile() {
        const QJsonObject view{{"type", "imageView"}, {"id", "v1"}, {"path", shot_}};
        const auto here = agent_message::activityMessage(view, true);
        QCOMPARE(here.value("images").toList().value(0).toString(),
                 QUrl::fromLocalFile(shot_).toString());
        const auto there = agent_message::activityMessage(view, true, mcp_media::Machine::Other);
        QCOMPARE(there.value("images").toList(), QVariantList{pathSource(shot_)});

        const QJsonObject result{
            {"content",
             QJsonArray{
                 QJsonObject{{"type", "image"},
                             {"media_ref", "sha256:" + QString(64, 'b')},
                             {"mime", "image/png"}},
                 QJsonObject{{"type", "image"}, {"omitted", true}, {"reason", "too_large"}}}}};
        const auto images = mcp_media::materializeImages(result, mcp_media::Machine::Other);
        for (const auto& image : images)
            QVERIFY2(image.toString().startsWith(mcp_media::machineImagePrefix),
                     qPrintable(image.toString()));
        QCOMPARE(images.size(), 2);
    }

    // An SSH window: the shared renderer with a host name.
    void markdownImagesComeFromTheMachine() {
        Machine machine;
        AgentWorkspaceView view;
        view.setHostName("build-node");
        view.setMachineImageReader(machine.reader());
        view.setActivePath(root_);
        view.resetMessages({}, "c1");
        QVERIFY(view.onOtherMachine());
        QCOMPARE(view.messageBaseUrl().scheme(), QStringLiteral("faifocode-machine"));

        const QString source = QString("See ![the shot](shot.png) and ![net](//host/x.png)\n\n"
                                       "![ref][one]\n\n[one]: <%1>\n\n`![code](shot.png)`")
                                   .arg(shot_);
        QString rendered = view.renderChatMarkdown(source, "m1");
        QVERIFY(imagesIn(rendered).isEmpty());
        QVERIFY(rendered.contains("shot.png"));
        QVERIFY(!rendered.contains(QUrl::fromLocalFile(shot_).toString()));
        QTRY_COMPARE(machine.reads.size(), 2);
        QSignalSpy changed(&view, &AgentWorkspaceView::machineImagesChanged);
        const int before = view.machineImageRevision();
        machine.reads.at(0).reply(reply(encoded(Qt::red, "JPEG")), {});
        machine.reads.at(1).reply(refusal("missing"), "missing");
        QCOMPARE(changed.size(), 2);
        QVERIFY(view.machineImageRevision() > before);
        rendered = view.renderChatMarkdown(source, "m1");
        QCOMPARE(imagesIn(rendered).size(), 1);
        QVERIFY(redAt(QUrl(imagesIn(rendered).constFirst())));
        QVERIFY(rendered.contains("no longer exists"));
        QVERIFY(!rendered.contains(QUrl::fromLocalFile(shot_).toString()));

        // The viewer gets the machine's bytes, and nothing before they are here.
        const QUrl shown = view.shownImage(QUrl(pathSource("shot.png")));
        QVERIFY(redAt(shown));
        QCOMPARE(view.imageCaption(shown), QStringLiteral("shot.png"));
        QVERIFY(view.shownImage(QUrl(pathSource("later.png"))).isEmpty());
    }

    // Markdown this app's rewrite reads differently from Qt's parser must not load a local file.
    void noMarkdownFormReachesThisDisk_data() {
        QTest::addColumn<QString>("source");
        const QString url = QUrl::fromLocalFile(shot_).toString();
        QTest::newRow("absolute") << QString("![a](%1)").arg(shot_);
        QTest::newRow("file url") << QString("![a](%1)").arg(url);
        QTest::newRow("angle") << QString("![a](<%1>)").arg(shot_);
        QTest::newRow("title") << QString("![a](%1 \"t\")").arg(shot_);
        QTest::newRow("reference") << QString("![a][x]\n\n[x]: %1").arg(shot_);
        QTest::newRow("shortcut") << QString("![x]\n\n[x]: %1").arg(shot_);
        QTest::newRow("definition on the next line") << QString("![a][x]\n\n[x]:\n  %1").arg(shot_);
        QTest::newRow("definition in a quote") << QString("![a][x]\n\n> [x]: %1").arg(shot_);
        QTest::newRow("in a link") << QString("[![a](%1)](https://example.com)").arg(shot_);
        QTest::newRow("nested label") << QString("![a ![b](%1)](%1)").arg(shot_);
        QTest::newRow("table") << QString("| a |\n|---|\n| ![a](%1) |").arg(shot_);
        QTest::newRow("split lines") << QString("![a\nb](%1)").arg(shot_);
        QTest::newRow("escaped") << QString("![a](%1)").arg(QString(shot_).replace(".", "\\."));
        QTest::newRow("html") << QString("<img src=\"%1\">").arg(url);
        QTest::newRow("list") << QString("- ![a](%1)\n  1. ![b](%2)").arg(shot_, url);
    }
    void noMarkdownFormReachesThisDisk() {
        QFETCH(QString, source);
        AgentWorkspaceView view;
        view.setHostName("build-node");
        view.setActivePath(root_);
        const QString shown = view.renderChatMarkdown(source, "m1");
        QVERIFY2(imagesIn(shown).isEmpty(), qPrintable(shown));
    }

    void aLinkIsPlacedByItsTextAlone() {
        const QStringList worktrees{"/srv/repo", "/srv/repo/nested", "/srv/other"};
        using Kind = MachineTranscriptLink::Kind;
        const auto resolve = [&](const QString& link) {
            return resolveMachineTranscriptLink(link, "/srv/repo", worktrees, "build-node");
        };
        const auto source = resolve("src/main.cpp:12");
        QCOMPARE(source.kind, Kind::File);
        QCOMPARE(source.path, QStringLiteral("/srv/repo/src/main.cpp"));
        QCOMPARE(source.line, 12);
        QCOMPARE(resolve("/srv/repo/nested/a.cpp").worktree, QStringLiteral("/srv/repo/nested"));
        QCOMPARE(resolve("file:///srv/other/a.cpp").path, QStringLiteral("/srv/other/a.cpp"));
        // A file that exists on This Mac but in none of the machine's worktrees.
        for (const QString& link :
             {shot_, QStringLiteral("../secret.txt"), QStringLiteral("~/.ssh/config"),
              QStringLiteral("//host/share/a.txt"), QStringLiteral("file://host/share/a.txt")}) {
            const auto refused = resolve(link);
            QVERIFY2(refused.kind == Kind::Refused, qPrintable(link));
            QVERIFY(!refused.reason.isEmpty());
        }
        QCOMPARE(resolve("https://example.com/a").kind, Kind::Url);
    }
};

QTEST_MAIN(MachineImagesTest)
#include "MachineImagesTest.moc"
