#include "editor/ImageView.h"

#include "core/WorkspaceFileSystem.h"
#include "editor/MachineImage.h"

#include "FaifoAppearance.h"

#include <QBuffer>
#include <QDateTime>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QMap>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace {
QString writeImage(const QTemporaryDir& folder, const QString& name, const QSize& size) {
    const QString path = folder.filePath(name);
    QImage image(size, QImage::Format_ARGB32);
    image.fill(QColor(20, 120, 220, 128));
    return image.save(path) ? path : QString{};
}

void writeText(const QString& path, const QByteArray& content) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(content);
}

QByteArray pngBytes(const QSize& size, const QColor& color) {
    QImage image(size, QImage::Format_ARGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    return image.save(&buffer, "PNG") ? bytes : QByteArray{};
}

// A machine that only answers reads, from memory.
class ImageMachine final : public faifocode::WorkspaceFileSystem {
  public:
    QMap<QString, QByteArray> files;

    [[nodiscard]] QString machineName() const override { return QStringLiteral("build-node"); }
    [[nodiscard]] qint64 maximumFileBytes() const override { return 1024 * 1024; }
    void list(const QString&, QObject*, ListCallback callback) override {
        callback({false, QStringLiteral("Not listed here."), {}});
    }
    [[nodiscard]] Status stat(const QString& path) override {
        return {true, {}, files.contains(path), false, files.value(path).size(), {}};
    }
    [[nodiscard]] ReadResult read(const QString& path) override {
        if (!files.contains(path))
            return {false, QStringLiteral("The file no longer exists."), {}, {}};
        return {true, {}, files.value(path), {}};
    }
    [[nodiscard]] Result write(const QString&, const QByteArray&, const QByteArray&,
                               bool) override {
        return refused();
    }
    [[nodiscard]] Result rename(const QString&, const QString&) override { return refused(); }
    [[nodiscard]] Result moveToTrash(const QString&) override { return refused(); }
    [[nodiscard]] Result makeDirectory(const QString&) override { return refused(); }

  private:
    static Result refused() { return {false, QStringLiteral("Read only."), {}}; }
};
} // namespace

class ImageViewTest final : public QObject {
    Q_OBJECT

  private slots:
    // Only an image Qt can decode opens as one; text and a file named .png that is not one
    // stay with the text editor.
    void opensOnlyDecodableImages() {
        QTemporaryDir folder;
        QVERIFY(faifocode::ImageView::canShow(writeImage(folder, "logo.png", {4, 4})));
        QVERIFY(faifocode::ImageView::canShow(writeImage(folder, "photo.JPG", {4, 4})));
        writeText(folder.filePath("notes.txt"), "plain text");
        QVERIFY(!faifocode::ImageView::canShow(folder.filePath("notes.txt")));
        writeText(folder.filePath("broken.png"), "not a picture");
        QVERIFY(!faifocode::ImageView::canShow(folder.filePath("broken.png")));
        writeText(folder.filePath("mark.svg"),
                  "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='16'>"
                  "<rect width='24' height='16' fill='red'/></svg>");
        QVERIFY(faifocode::ImageView::canShow(folder.filePath("mark.svg")));
        QVERIFY(!faifocode::ImageView::canShow(folder.filePath("missing.png")));
    }

    void captionNamesSizeFormatAndBytes() {
        QTemporaryDir folder;
        const QString path = writeImage(folder, "logo.png", {12, 8});
        faifocode::ImageView view;
        QVERIFY(view.load(path));
        QCOMPARE(view.imageSize(), QSize(12, 8));
        QCOMPARE(view.displayName(), QStringLiteral("logo.png"));
        QVERIFY2(view.caption().startsWith(QStringLiteral("12 × 8 · PNG · ")),
                 qPrintable(view.caption()));
        auto* caption = view.findChild<QLabel*>("imageViewCaption");
        QVERIFY(caption);
        QCOMPARE(caption->text(), view.caption());
        // A vector image reports its own size, not the sharper size it is drawn at.
        writeText(folder.filePath("mark.svg"),
                  "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='16'/>");
        QVERIFY(view.load(folder.filePath("mark.svg")));
        QCOMPARE(view.imageSize(), QSize(24, 16));
        QString error;
        writeText(folder.filePath("broken.png"), "not a picture");
        QVERIFY(!view.load(folder.filePath("broken.png"), &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(view.imageSize(), QSize(24, 16));
    }

    // A large picture is fitted to the tab and a small one is never enlarged; zoom and the
    // actual size leave fitting until it is asked for again.
    void fitsLargePicturesAndZooms() {
        QTemporaryDir folder;
        faifocode::ImageView view;
        view.resize(300, 300);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QVERIFY(view.load(writeImage(folder, "large.png", {1200, 600})));
        QVERIFY(view.fitted());
        QVERIFY(view.scale() < 0.3);
        view.zoomIn();
        QVERIFY(!view.fitted());
        view.actualSize();
        QCOMPARE(view.scale(), 1.0);
        view.zoomOut();
        QVERIFY(view.scale() < 1.0);
        view.fitToWindow();
        QVERIFY(view.fitted());
        QVERIFY(view.load(writeImage(folder, "small.png", {16, 16})));
        QCOMPARE(view.scale(), 1.0);
    }

    void reloadsWhenTheFileChanges() {
        QTemporaryDir folder;
        const QString path = writeImage(folder, "icon.png", {8, 8});
        // The watcher on Windows tells a rewrite by its modification time alone, and two writes in
        // one clock tick share it, so the first version is made older than the second.
        QFile first(path);
        QVERIFY(first.open(QIODevice::ReadWrite));
        QVERIFY(first.setFileTime(QDateTime::currentDateTime().addSecs(-60),
                                  QFileDevice::FileModificationTime));
        first.close();
        faifocode::ImageView view;
        QVERIFY(view.load(path));
        QSignalSpy reloaded(&view, &faifocode::ImageView::reloaded);
        QImage bigger(20, 10, QImage::Format_ARGB32);
        bigger.fill(Qt::green);
        QVERIFY(bigger.save(path));
        QTRY_VERIFY_WITH_TIMEOUT(reloaded.count() > 0, 5000);
        QCOMPARE(view.imageSize(), QSize(20, 10));
    }

    void followsTheThemeLive() {
        QTemporaryDir folder;
        faifocode::ImageView view;
        QVERIFY(view.load(writeImage(folder, "logo.png", {4, 4})));
        auto& appearance = faifo::Appearance::instance();
        const auto mode = appearance.mode();
        auto* caption = view.findChild<QLabel*>("imageViewCaption");
        QVERIFY(caption);
        appearance.setMode(faifo::Appearance::Mode::Light);
        const QColor light = caption->palette().color(QPalette::Window);
        appearance.setMode(faifo::Appearance::Mode::Dark);
        QVERIFY(caption->palette().color(QPalette::Window) != light);
        appearance.setMode(mode);
    }

    // The machine's path also exists on this computer, with another picture: only the machine's
    // bytes are shown, and a change of the local file is not noticed.
    void showsTheMachinesImageNotTheLocalFile() {
        QTemporaryDir folder;
        const QString path = writeImage(folder, "logo.png", {4, 4});
        ImageMachine machine;
        machine.files.insert(path, pngBytes({30, 20}, Qt::red));
        faifocode::ImageView view;
        view.setFileSystem(&machine);
        QString error;
        QVERIFY2(view.load(path, &error), qPrintable(error));
        QCOMPARE(view.imageSize(), QSize(30, 20));
        QVERIFY2(view.caption().startsWith(QStringLiteral("30 × 20 · PNG · ")),
                 qPrintable(view.caption()));
        QSignalSpy reloaded(&view, &faifocode::ImageView::reloaded);
        QVERIFY(!writeImage(folder, "logo.png", {6, 6}).isEmpty());
        QTest::qWait(400);
        QCOMPARE(reloaded.count(), 0);
        QCOMPARE(view.imageSize(), QSize(30, 20));

        // Gone or damaged on the machine: the reason is named and the picture stays, although
        // the local file could be read.
        machine.files.remove(path);
        QVERIFY(!view.reload(&error));
        QCOMPARE(error, QStringLiteral("The file no longer exists."));
        machine.files.insert(path, pngBytes({30, 20}, Qt::red).first(40));
        error.clear();
        QVERIFY(!view.reload(&error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(view.imageSize(), QSize(30, 20));
    }

    // A window whose machine went away does not fall back to this computer's disk.
    void aMachineThatWentAwayLeavesNoLocalRead() {
        QTemporaryDir folder;
        const QString path = writeImage(folder, "logo.png", {4, 4});
        faifocode::ImageView view;
        {
            ImageMachine machine;
            view.setFileSystem(&machine);
        }
        QString error;
        QVERIFY(!view.load(path, &error));
        QCOMPARE(error, QStringLiteral("The machine is not connected."));
        QVERIFY(view.imageSize().isEmpty());
    }

    // An SVG from a machine cannot pull in a file of this computer; inline data still shows.
    void aMachinesSvgReadsNoLocalFile() {
        QTemporaryDir folder;
        QFile secret(folder.filePath("secret.png"));
        QVERIFY(secret.open(QIODevice::WriteOnly));
        secret.write(pngBytes({10, 10}, Qt::red));
        secret.close();
        const auto svg = [](const QByteArray& href) {
            return QByteArray("<?xml version='1.0'?><!DOCTYPE svg><svg "
                              "xmlns='http://www.w3.org/2000/svg' "
                              "xmlns:xlink='http://www.w3.org/1999/xlink' width='10' height='10'>"
                              "<image width='10' height='10' xlink:href='") +
                   href + "'/></svg>";
        };
        const QByteArray path = secret.fileName().toUtf8();
        for (const QByteArray& href : {path, "file://" + path}) {
            const auto outside = faifocode::machine_image::vector(svg(href), 1.0);
            QVERIFY2(outside.error.isEmpty(), qPrintable(outside.error));
            QCOMPARE(outside.image.pixelColor(5, 5).alpha(), 0);
        }
        const auto inlined = faifocode::machine_image::vector(
            svg("data:image/png;base64," + pngBytes({10, 10}, Qt::red).toBase64()), 1.0);
        QCOMPARE(inlined.image.pixelColor(5, 5), QColor(Qt::red));

        // An SVG named .png does not reach the SVG decoder, and one that asks for a huge canvas
        // or is damaged is refused with a reason.
        QVERIFY(!faifocode::machine_image::raster(svg(path)).error.isEmpty());
        QVERIFY(!faifocode::machine_image::vector("<svg width='4", 1.0).error.isEmpty());
        QVERIFY(!faifocode::machine_image::vector(
                     "<svg xmlns='http://www.w3.org/2000/svg' width='90000' height='90000'/>", 1.0)
                     .error.isEmpty());
    }
};

QTEST_MAIN(ImageViewTest)
#include "ImageViewTest.moc"
