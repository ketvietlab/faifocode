#include "editor/ImageView.h"

#include "FaifoAppearance.h"

#include <QDateTime>
#include <QFile>
#include <QImage>
#include <QLabel>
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
};

QTEST_MAIN(ImageViewTest)
#include "ImageViewTest.moc"
