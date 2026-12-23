#include "ui/BrandLockup.h"
#include "FaifoAppearance.h"
#include "FaifoButton.h"
#include "FaifoTokens.h"
#include "ui/AboutDialog.h"
#include "ui/BundledFonts.h"
#include "ui/InterfaceZoom.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFontInfo>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTest>

using faifocode::BrandLockup;

// The logo of each product: the drawn FaifoCode word (the mock's BrandLockup.qml has the same
// geometry) and the FaifoText lockup.
class BrandLockupTest : public QObject {
    Q_OBJECT
    QList<QUrl> openedUrls_;

  public slots:
    void recordUrl(const QUrl& url) { openedUrls_.append(url); }

  private slots:
    void initTestCase() {
        Q_INIT_RESOURCE(faifocode_brand_lockup_fonts);
        Q_INIT_RESOURCE(faifocode_brand_lockup_fonts_mono);
        Q_INIT_RESOURCE(faifocode_brand_lockup_mark);
        QVERIFY(faifocode::registerBundledFonts().contains(QStringLiteral("Porto Faifo Sans")));
    }

    void geometryFollowsTheApprovedRatios_data() {
        QTest::addColumn<qreal>("zoom");
        QTest::newRow("100%") << 1.0;
        QTest::newRow("150%") << 1.5;
        QTest::newRow("300%") << 3.0;
    }
    void geometryFollowsTheApprovedRatios() {
        QFETCH(qreal, zoom);
        auto& appearance = faifo::Appearance::instance();
        appearance.setZoom(zoom);
        BrandLockup lockup(BrandLockup::Edition::Lite);
        lockup.setWordSize(17);
        lockup.resize(lockup.sizeHint());
        const qreal word = faifo::Appearance::scale(17, zoom);
        QCOMPARE(lockup.scaledWordSize(), word);
        QCOMPARE(lockup.markRect().width(), word * 1.45);
        QCOMPARE(lockup.markRect().height(), word * 1.45);
        QVERIFY(qAbs(lockup.wordRect().left() - lockup.markRect().right() -
                     lockup.markRect().width() * 0.12) < 0.001);
        const QFontInfo info(lockup.wordFont());
        QCOMPARE(info.family(), QStringLiteral("Porto Faifo Sans"));
        QCOMPARE(info.weight(), int(QFont::Bold));
        QVERIFY(lockup.wordRect().right() <= lockup.width() + 0.5);
        QVERIFY(lockup.wordRect().top() >= -0.5);
        QVERIFY(lockup.wordRect().bottom() <= lockup.height() + 0.5);

        // The FaifoCode word fills a box of the same height, at the drawing's own proportions.
        BrandLockup logo(BrandLockup::Edition::Pro);
        logo.setWordSize(17);
        logo.resize(logo.sizeHint());
        QVERIFY(logo.markRect().isEmpty());
        QCOMPARE(logo.wordRect().height(), word * 1.45);
        QVERIFY(qAbs(logo.wordRect().width() / logo.wordRect().height() - 446.64 / 101) < 0.001);
        QVERIFY(QRectF(logo.rect()).adjusted(-0.5, -0.5, 0.5, 0.5).contains(logo.wordRect()));
        appearance.setZoom(1.0);
    }

    void editionsExposeTheirProductNames() {
        BrandLockup lite(BrandLockup::Edition::Lite);
        BrandLockup pro(BrandLockup::Edition::Pro);
        QCOMPARE(lite.accessibleName(), QStringLiteral("FaifoText"));
        QCOMPARE(pro.accessibleName(), QStringLiteral("FaifoCode"));
    }

    void coloursFollowTheTheme() {
        auto& appearance = faifo::Appearance::instance();
        BrandLockup lockup(BrandLockup::Edition::Lite);
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
            appearance.setMode(mode);
            QCOMPARE(lockup.brandColor(), faifo::Tokens::color(u"accent-text", appearance.theme()));
            QCOMPARE(lockup.textColor(), faifo::Tokens::color(u"text-main", appearance.theme()));
        }
        appearance.setMode(faifo::Appearance::Mode::Light);
    }

    void drawsTheFaifoCodeWordInTheColoursOfTheTheme() {
        auto& appearance = faifo::Appearance::instance();
        BrandLockup logo(BrandLockup::Edition::Pro);
        logo.setWordSize(64);
        logo.resize(logo.sizeHint());
        struct Look {
            faifo::Appearance::Mode mode;
            QRgb ink, accent, bridge;
        };
        const Look looks[] = {
            {faifo::Appearance::Mode::Light, 0xff020c57, 0xff003bec, 0xff3f8bfc},
            {faifo::Appearance::Mode::Dark, 0xffffffff, 0xff3563ff, 0xff01c6fc},
        };
        for (const auto& look : looks) {
            appearance.setMode(look.mode);
            QImage image(logo.size() * 2, QImage::Format_ARGB32_Premultiplied);
            image.setDevicePixelRatio(2);
            image.fill(Qt::transparent);
            logo.render(&image, {}, {}, QWidget::DrawChildren);
            const QRectF box = logo.wordRect();
            // Points of the drawing: the stem of the i, the stem of the d, the bar of the e.
            const auto colourAt = [&](const QPointF& point) {
                const qreal scale = box.height() / 101;
                return image.pixel((box.topLeft() + point * scale).toPoint() * 2);
            };
            QCOMPARE(colourAt({129, 65}), look.ink);
            QCOMPARE(colourAt({384, 50}), look.accent);
            QCOMPARE(colourAt({430, 60}), look.bridge);
        }
        appearance.setMode(faifo::Appearance::Mode::Light);
    }

    void rendersTheFaifoTextMark() {
        BrandLockup lockup(BrandLockup::Edition::Lite);
        lockup.resize(lockup.sizeHint());
        const QImage image = lockup.grab().toImage();
        const QPoint markCentre = lockup.markRect().center().toPoint() * image.devicePixelRatio();
        QVERIFY2(qAlpha(image.pixel(markCentre)) > 200, "the mark is drawn");
    }

    void aboutDialogShowsTheLockupAndVersion() {
        QCoreApplication::setApplicationVersion(QStringLiteral("9.8.7"));
        QWidget window;
        window.resize(600, 400);
        window.show();
        faifocode::showAboutDialog(&window, BrandLockup::Edition::Pro);
        auto* dialog = window.findChild<QWidget*>(QStringLiteral("aboutDialog"));
        QVERIFY(dialog);
        auto* lockup = dialog->findChild<BrandLockup*>();
        QVERIFY(lockup);
        QCOMPARE(lockup->edition(), BrandLockup::Edition::Pro);
        QCOMPARE(dialog->findChild<QLabel*>(QStringLiteral("aboutVersion"))->text(),
                 QStringLiteral("Version 9.8.7"));
        // Reopening raises the same dialog instead of stacking another.
        faifocode::showAboutDialog(&window, BrandLockup::Edition::Pro);
        QCOMPARE(window.findChildren<QWidget*>(QStringLiteral("aboutDialog")).size(), 1);
    }

    void installedAboutLayouts() {
        using Edition = BrandLockup::Edition;
        struct Layout {
            Edition edition;
            QString application;
            QString licenses;
        };
        const QList<Layout> layouts{
            {Edition::Lite, "Lite.app/Contents/MacOS", "Lite.app/Contents/Resources/licenses"},
            {Edition::Pro, "Pro.app/Contents/MacOS", "Pro.app/Contents/Resources/licenses"},
            {Edition::Lite, "bin", "share/licenses/faifocode-cm"},
            {Edition::Pro, "bin", "share/licenses/faifocode"},
            {Edition::Lite, ".", "licenses"},
            {Edition::Pro, ".", "licenses"}};
        for (const auto& layout : layouts) {
            QTemporaryDir temporary;
            QVERIFY(temporary.isValid());
            QDir root(temporary.path());
            QVERIFY(root.mkpath(layout.application));
            QVERIFY(root.mkpath(layout.licenses));
            for (const auto& name : {"LICENSE", "THIRD_PARTY_NOTICES.md"}) {
                QFile file(root.filePath(layout.licenses + "/" + name));
                QVERIFY(file.open(QIODevice::WriteOnly));
                file.write("Synthetic license fixture\n");
            }
            const QString revision(40, QLatin1Char('a'));
            const auto information = faifocode::aboutInformation(
                layout.edition, root.filePath(layout.application), revision);
            QCOMPARE(information.revision, revision);
            QCOMPARE(information.source.toString(),
                     "https://github.com/ketvietlab/faifocode/tree/" + revision);
            QCOMPARE(QDir(information.licenses.toLocalFile()).absolutePath(),
                     QDir(root.filePath(layout.licenses)).absolutePath());
            QVERIFY(QFileInfo::exists(information.notices.toLocalFile()));
        }
    }

    void aboutSourceAndNoticeActionsAndMissingFiles() {
        QWidget window;
        window.resize(700, 640);
        window.show();
        const QString revision(40, QLatin1Char('a'));
        faifocode::AboutInformation information{
            revision, QUrl("https://github.com/ketvietlab/faifocode/tree/" + revision),
            QUrl::fromLocalFile("/synthetic/licenses/THIRD_PARTY_NOTICES.md"),
            QUrl::fromLocalFile("/synthetic/licenses")};
        QDesktopServices::setUrlHandler("https", this, "recordUrl");
        QDesktopServices::setUrlHandler("file", this, "recordUrl");
        openedUrls_.clear();
        faifocode::showAboutDialog(&window, BrandLockup::Edition::Pro, information);
        auto* dialog = window.findChild<QWidget*>("aboutDialog");
        QVERIFY(dialog);
        for (const auto& name : {"aboutSource", "aboutNotices", "aboutLicenses"}) {
            auto* button = dialog->findChild<faifo::Button*>(name);
            QVERIFY(button && button->isEnabled());
            button->setFocus();
            QTest::keyClick(button, Qt::Key_Space);
        }
        QCOMPARE(openedUrls_,
                 QList<QUrl>({information.source, information.notices, information.licenses}));
        QDesktopServices::unsetUrlHandler("https");
        QDesktopServices::unsetUrlHandler("file");
        delete dialog;
        QTemporaryDir empty;
        information =
            faifocode::aboutInformation(BrandLockup::Edition::Lite, empty.path(), "unknown");
        faifocode::showAboutDialog(&window, BrandLockup::Edition::Lite, information);
        dialog = window.findChild<QWidget*>("aboutDialog");
        QVERIFY(dialog);
        for (const auto& name : {"aboutSource", "aboutNotices", "aboutLicenses"})
            QVERIFY(!dialog->findChild<faifo::Button*>(name)->isEnabled());
        QVERIFY(!dialog->findChild<QLabel*>("aboutAccessStatus")->text().isEmpty());
        information = faifocode::aboutInformation(BrandLockup::Edition::Lite, empty.path(),
                                                  revision + "-dirty");
        QVERIFY(!information.source.isEmpty());
        delete dialog;
        faifocode::showAboutDialog(&window, BrandLockup::Edition::Lite, information);
        QVERIFY(window.findChild<QLabel*>("aboutAccessStatus")->text().contains("Uncommitted"));
    }

    void aboutLayoutAndCaptures_data() {
        QTest::addColumn<bool>("lite");
        QTest::newRow("FaifoText") << true;
        QTest::newRow("FaifoCode") << false;
    }

    void aboutLayoutAndCaptures() {
        QFETCH(bool, lite);
        QCoreApplication::setApplicationVersion(QStringLiteral("9.8.7"));
        auto& appearance = faifo::Appearance::instance();
        QWidget window;
        window.resize(680, 420);
        window.show();
        const QString revision(40, QLatin1Char('a'));
        const faifocode::AboutInformation information{
            revision, QUrl("https://github.com/ketvietlab/faifocode/tree/" + revision), {}, {}};
        const auto edition = lite ? BrandLockup::Edition::Lite : BrandLockup::Edition::Pro;
        faifocode::showAboutDialog(&window, edition, information);
        for (const auto mode : {faifo::Appearance::Mode::Light, faifo::Appearance::Mode::Dark}) {
            appearance.setMode(mode);
            for (const auto percent : faifocode::InterfaceZoomMetrics::steps()) {
                const auto zoom = percent / 100.0;
                appearance.setZoom(zoom);
                QCoreApplication::processEvents();
                auto* dialog = window.findChild<QWidget*>("aboutDialog");
                QCOMPARE(dialog->findChild<QLabel*>("aboutRevision")
                             ->palette()
                             .color(QPalette::WindowText),
                         faifo::Tokens::color(u"text-main", appearance.theme()));
                const auto buttons = dialog->findChildren<faifo::Button*>();
                auto* scroll = dialog->findChild<QScrollArea*>("aboutScrollArea");
                for (auto* button : buttons) {
                    if (scroll->widget()->isAncestorOf(button)) {
                        scroll->ensureWidgetVisible(button);
                        QCoreApplication::processEvents();
                        QVERIFY(button->height() >= button->sizeHint().height());
                    }
                    QVERIFY(button->width() >= button->minimumSizeHint().width());
                    QVERIFY(window.rect().contains(
                        QRect(button->mapTo(&window, QPoint()), button->size())));
                }
                const QString output = qEnvironmentVariable("FAIFOCODE_ABOUT_CAPTURE_DIR");
                if (!output.isEmpty() && (percent == 100 || percent == 125)) {
                    window.resize(700, 720);
                    scroll->verticalScrollBar()->setValue(0);
                    QCoreApplication::processEvents();
                    QVERIFY(scroll->viewport()->height() >= scroll->widget()->sizeHint().height());
                    QVERIFY(QDir().mkpath(output));
                    const QString name =
                        QString("about-%1-%2-%3.png")
                            .arg(QString::fromLatin1(QTest::currentDataTag()))
                            .arg(mode == faifo::Appearance::Mode::Dark ? "dark" : "light")
                            .arg(zoom);
                    QVERIFY(window.grab().save(QDir(output).filePath(name)));
                    window.resize(680, 420);
                }
            }
        }
        appearance.setZoom(1.0);
        appearance.setMode(faifo::Appearance::Mode::Light);
    }
};

QTEST_MAIN(BrandLockupTest)
#include "BrandLockupTest.moc"
