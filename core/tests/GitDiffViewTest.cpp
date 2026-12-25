#include "git/GitDiffView.h"
#include "FaifoAppearance.h"
#include "FaifoBadge.h"
#include "FaifoTokens.h"
#include "RenamedFont.h"
#include "git/GitDiffHeader.h"
#include "ui/BundledFonts.h"
#include "ui/Theme.h"
#include "ui/theme/ColorScheme.h"
#include <QScrollBar>
#include <QWheelEvent>

#include <QAbstractButton>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTableView>
#include <QtTest>

class GitDiffViewTest final : public QObject {
    Q_OBJECT

  private slots:
    void rendersStructuredInlineDiff();
    void schemeUpdatePreservesModelAndSelection();
    void treatsHeaderLikeHunkLinesAsContent();
    void aLongLineScrollsSidewaysAndOpensQuickly();
    void theHeaderFitsANarrowPane_data();
    void theHeaderFitsANarrowPane();
    void theHeaderNamesItsActionsWhenThereIsRoom();
    // Last: it registers the bundled fonts for the process.
    void codeIsHeavierOnlyWhereTheThemeAsks();
};

void GitDiffViewTest::rendersStructuredInlineDiff() {
    qApp->setStyleSheet(QStringLiteral("QWidget { font-family: Helvetica; font-size: 20px; }"));

    faifocode::ThemePalette palette;
    palette.dark = true;
    palette.panelBackground = QStringLiteral("#1d2228");
    palette.panelSubtle = QStringLiteral("#171b20");
    palette.textMain = QStringLiteral("#cdd2d8");
    palette.textSecondary = QStringLiteral("#b4bac4");
    palette.textMuted = QStringLiteral("#858d99");
    palette.accent = QStringLiteral("#5968df");
    palette.accentActive = QStringLiteral("#4c59c9");
    palette.accentSubtle = QStringLiteral("#252b42");
    palette.positive = QStringLiteral("#40c97b");
    palette.danger = QStringLiteral("#ef665c");

    const QString diff = QString::fromUtf8("diff --git a/example.cpp b/example.cpp\n"
                                           "index 1111111..2222222 100644\n"
                                           "--- a/example.cpp\n"
                                           "+++ b/example.cpp\n"
                                           "@@ -1,2 +1,2 @@\n"
                                           " int unchanged = 0;\n"
                                           "-int before = 1;\n"
                                           "+int after = 2;\n");

    faifocode::GitDiffView view;
    view.setDiff(QStringLiteral("/repo/example.cpp"), faifocode::GitDiffMode::Unstaged, diff,
                 palette);

    QCOMPARE(view.filePath(), QStringLiteral("/repo/example.cpp"));
    QCOMPARE(view.mode(), faifocode::GitDiffMode::Unstaged);

    auto* table = view.findChild<QTableView*>();
    QVERIFY(table != nullptr);
    QCOMPARE(table->font().family(), QStringLiteral("Porto Faifo Mono"));
    QCOMPARE(table->font().pixelSize(), 14);
    const QFont renderedCodeFont = table->model()->index(1, 3).data(Qt::FontRole).value<QFont>();
    QCOMPARE(renderedCodeFont.family(), QStringLiteral("Porto Faifo Mono"));
    QCOMPARE(renderedCodeFont.pixelSize(), 14);
    QVERIFY(renderedCodeFont.family() != QStringLiteral("Helvetica"));
    QCOMPARE(table->verticalHeader()->defaultSectionSize(), 24);
    QCOMPARE(table->model()->rowCount(), 4);
    QVERIFY(table->columnWidth(0) < 46);
    QCOMPARE(table->columnWidth(0), table->columnWidth(1));
    QCOMPARE(table->columnSpan(0, 0), 4);
    QCOMPARE(table->model()->index(0, 0).data().toString(), QStringLiteral("@@ -1,2 +1,2 @@"));
    QCOMPARE(table->model()->index(1, 0).data().toString(), QStringLiteral("1"));
    QCOMPARE(table->model()->index(1, 1).data().toString(), QStringLiteral("1"));
    QCOMPARE(table->model()->index(2, 0).data().toString(), QStringLiteral("2"));
    QVERIFY(table->model()->index(2, 1).data().toString().isEmpty());
    QCOMPARE(table->model()->index(2, 2).data().toString(), QString::fromUtf8("−"));
    QCOMPARE(table->model()->index(2, 3).data().toString(), QStringLiteral("int before = 1;"));
    QVERIFY(table->model()->index(2, 3).data(Qt::BackgroundRole).isValid());
    QVERIFY(table->model()->index(2, 3).data(Qt::BackgroundRole).value<QColor>() !=
            QColor(palette.panelBackground));
    QCOMPARE(table->model()->index(2, 3).data(Qt::ForegroundRole).value<QColor>(),
             faifo::Tokens::color(u"text-main", faifo::Theme::Dark));
    QVERIFY(table->model()->index(2, 3).data(Qt::ForegroundRole).value<QColor>() !=
            QColor(palette.danger));
    QVERIFY(table->model()->index(3, 0).data().toString().isEmpty());
    QCOMPARE(table->model()->index(3, 1).data().toString(), QStringLiteral("2"));
    QCOMPARE(table->model()->index(3, 2).data().toString(), QStringLiteral("+"));
    QCOMPARE(table->model()->index(3, 3).data().toString(), QStringLiteral("int after = 2;"));
    QVERIFY(table->model()->index(3, 3).data(Qt::BackgroundRole).isValid());
    QVERIFY(table->model()->index(3, 3).data(Qt::BackgroundRole).value<QColor>() !=
            QColor(palette.panelBackground));
    QCOMPARE(table->model()->index(3, 3).data(Qt::ForegroundRole).value<QColor>(),
             faifo::Tokens::color(u"text-main", faifo::Theme::Dark));
    QVERIFY(table->model()->index(3, 3).data(Qt::ForegroundRole).value<QColor>() !=
            QColor(palette.positive));

    const QVariantList syntaxColors = table->model()->index(3, 3).data(Qt::UserRole + 1).toList();
    QVERIFY(syntaxColors.contains(QColor(palette.accent)));

    auto customTypography = faifocode::EditorSettings::defaults();
    customTypography.fontSizePixels = 15;
    customTypography.lineHeightPixels = 28;
    view.applyEditorSettings(customTypography);
    const QFont customDiffFont = table->model()->index(1, 3).data(Qt::FontRole).value<QFont>();
    QCOMPARE(customDiffFont.pixelSize(), 15);
    QCOMPARE(table->verticalHeader()->defaultSectionSize(), 28);

    view.resize(800, 320);
    view.show();
    qApp->processEvents();
    QImage rendered(table->viewport()->size(), QImage::Format_ARGB32_Premultiplied);
    rendered.fill(Qt::transparent);
    table->viewport()->render(&rendered);
    const int backgroundX = table->columnViewportPosition(3) + table->columnWidth(3) - 12;
    const int deletionY = table->rowViewportPosition(2) + table->rowHeight(2) / 2;
    QCOMPARE(rendered.pixelColor(backgroundX, deletionY).rgba(),
             table->model()->index(2, 3).data(Qt::BackgroundRole).value<QColor>().rgba());

    bool foundStats = false;
    for (const auto* label : view.findChildren<QLabel*>()) {
        if (label->objectName() == QStringLiteral("diffStats")) {
            QCOMPARE(label->text(), QString::fromUtf8("+1  −1"));
            foundStats = true;
        }
    }
    QVERIFY(foundStats);

    const int shortGutter = table->columnWidth(0);
    view.setDiff(QStringLiteral("/repo/example.cpp"), faifocode::GitDiffMode::Unstaged,
                 QStringLiteral("@@ -999,2 +999,2 @@\n context\n+change\n"), palette);
    const int fourDigitGutter = table->columnWidth(0);
    QVERIFY(fourDigitGutter > shortGutter);
    QCOMPARE(table->columnWidth(0), table->columnWidth(1));
    view.setDiff(QStringLiteral("/repo/example.cpp"), faifocode::GitDiffMode::Unstaged, diff,
                 palette);
    QVERIFY(table->columnWidth(0) < fourDigitGutter);
}

void GitDiffViewTest::schemeUpdatePreservesModelAndSelection() {
    auto scheme = faifocode::builtinColorScheme(faifocode::SchemeKind::Light);
    faifocode::GitDiffView view;
    view.setDiff(QStringLiteral("example.cpp"), faifocode::GitDiffMode::Unstaged,
                 QStringLiteral("@@ -1 +1 @@\n-int before = 1;\n+int after = 2;\n"),
                 faifocode::colorSchemePalette(scheme));
    auto* table = view.findChild<QTableView*>();
    QVERIFY(table);
    const auto* model = table->model();
    table->setCurrentIndex(model->index(2, 3));
    const auto selection = table->selectionModel()->selectedIndexes();
    const auto scroll = table->verticalScrollBar()->value();
    const auto original = model->index(2, 3).data(Qt::BackgroundRole).value<QColor>();
    view.applyColorScheme(scheme);
    QCOMPARE(model->index(2, 3).data(Qt::BackgroundRole).value<QColor>(), original);
    scheme.ui[QStringLiteral("chrome.panelBackground")] = QColor(0, 0, 0);
    scheme.diff[QStringLiteral("added")] = QColor(100, 120, 140, 128);
    scheme.diff[QStringLiteral("removed")] = QColor(20, 40, 60);
    scheme.ui[QStringLiteral("chrome.textMain")] = QColor(200, 210, 220);
    view.applyColorScheme(scheme);
    QCOMPARE(model->index(2, 3).data(Qt::ForegroundRole).value<QColor>(), QColor(200, 210, 220));
    QCOMPARE(table->model(), model);
    QCOMPARE(table->selectionModel()->selectedIndexes(), selection);
    QCOMPARE(table->verticalScrollBar()->value(), scroll);
    QCOMPARE(model->index(2, 3).data(Qt::BackgroundRole).value<QColor>().rgba(),
             QColor(50, 60, 70).rgba());
    QCOMPARE(model->index(1, 3).data(Qt::BackgroundRole).value<QColor>(), QColor(20, 40, 60));
}

void GitDiffViewTest::treatsHeaderLikeHunkLinesAsContent() {
    const QString patch = QStringLiteral("diff --git a/symbols.txt b/symbols.txt\n"
                                         "--- a/symbols.txt\n"
                                         "+++ b/symbols.txt\n"
                                         "@@ -5,2 +5,2 @@\n"
                                         "--- before\n"
                                         "+++ after\n"
                                         " int unchanged;\n"
                                         "diff --git a/second.txt b/second.txt\n"
                                         "--- a/second.txt\n"
                                         "+++ b/second.txt\n"
                                         "@@ -1 +1 @@\n"
                                         "--- second before\n"
                                         "+++ second after\n");
    faifocode::GitDiffView view;
    view.setDiff(QStringLiteral("/repo/symbols.txt"), faifocode::GitDiffMode::Combined, patch,
                 faifocode::currentThemePalette());
    auto* table = view.findChild<QTableView*>();
    QVERIFY(table);
    const auto* model = table->model();
    QCOMPARE(model->rowCount(), 7);
    QCOMPARE(model->index(1, 3).data().toString(), QStringLiteral("-- before"));
    QCOMPARE(model->index(2, 3).data().toString(), QStringLiteral("++ after"));
    QCOMPARE(model->index(3, 0).data().toString(), QStringLiteral("6"));
    QCOMPARE(model->index(3, 1).data().toString(), QStringLiteral("6"));
    QCOMPARE(model->index(5, 3).data().toString(), QStringLiteral("-- second before"));
    QCOMPARE(model->index(6, 3).data().toString(), QStringLiteral("++ second after"));
}

// A minified bundle puts its whole program on one line. The diff opens without a pause, the code
// column grows to the line so it scrolls sideways, and its end draws when scrolled into view.
void GitDiffViewTest::aLongLineScrollsSidewaysAndOpensQuickly() {
    QString line;
    while (line.size() < 266'000)
        line += QStringLiteral("import{Fragment as gt}from\"/_ket/view.js\";async function "
                               "hn(e){return!await e.mayDiscard()||e.readCurrent(\"é\")}");
    const QString changed = QString(line).replace(QStringLiteral("gt"), QStringLiteral("bt"));
    const QString patch = QStringLiteral("diff --git a/turn-record.mjs b/turn-record.mjs\n"
                                         "--- a/turn-record.mjs\n"
                                         "+++ b/turn-record.mjs\n"
                                         "@@ -1 +1 @@\n-") +
                          line + QStringLiteral("\n+") + changed + QStringLiteral("\n");

    faifocode::GitDiffView view;
    view.resize(900, 400);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QElapsedTimer timer;
    timer.start();
    view.setDiff(QStringLiteral("/repo/turn-record.mjs"), faifocode::GitDiffMode::Unstaged, patch,
                 faifocode::currentThemePalette());
    view.grab();
    const qint64 opened = timer.elapsed();
    qInfo("A %lld-character line opened and painted in %lld ms", qint64(line.size()), opened);
    QVERIFY2(opened < 300, qPrintable(QString::number(opened)));

    auto* table = view.findChild<QTableView*>();
    QVERIFY(table);
    auto* scrollBar = view.findChild<QScrollBar*>(QStringLiteral("diffCodeScroll"));
    QVERIFY(scrollBar);
    QTRY_VERIFY(scrollBar->isVisible());
    QVERIFY(scrollBar->maximum() > table->viewport()->width() * 100);
    const int numbersRight = table->columnWidth(0) + table->columnWidth(1) + table->columnWidth(2);

    // Scrolled to the end, the last characters of the added row draw at the right place.
    timer.restart();
    scrollBar->setValue(scrollBar->maximum());
    const QImage image = table->viewport()->grab().toImage();
    QVERIFY2(timer.elapsed() < 500, qPrintable(QString::number(timer.elapsed())));
    const QRect row = table->visualRect(table->model()->index(2, 3));
    QVERIFY(row.isValid());
    const QColor background = image.pixelColor(image.width() - 2, row.center().y());
    int ink = 0;
    for (int y = row.top(); y <= row.bottom(); ++y)
        for (int x = numbersRight; x < image.width(); ++x)
            ink += image.pixelColor(x, y) != background;
    QVERIFY2(ink > 50, qPrintable(QString::number(ink)));
    // The line numbers stay where they are.
    QCOMPARE(table->visualRect(table->model()->index(2, 1)).left(), table->columnWidth(0));

    // A sideways swipe moves the code back.
    const int before = scrollBar->value();
    QWheelEvent swipe(QPointF(400, 40), table->viewport()->mapToGlobal(QPointF(400, 40)),
                      QPoint(120, 0), QPoint(0, 0), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                      false);
    QApplication::sendEvent(table->viewport(), &swipe);
    QCOMPARE(scrollBar->value(), before - 120);

    const auto capture = qEnvironmentVariable("FAIFOCODE_DIFF_CAPTURE");
    if (!capture.isEmpty()) {
        scrollBar->setValue(scrollBar->maximum() / 2 + 37);
        QVERIFY(view.grab().save(capture));
    }

    // A tooltip does not carry the whole line.
    QVERIFY(table->model()->index(2, 3).data(Qt::ToolTipRole).toString().size() < 1100);
}

namespace {

const QString longPath = QStringLiteral("/home/developer/projects/faifocode/modules/remote/src/"
                                        "cloud/SecretServiceCredentialBackend.cpp");

// Every visible part of the header is whole: inside it, over nothing else, and at least as wide
// as what it draws.
void verifyNothingIsClipped(const faifocode::GitDiffHeader& header) {
    QList<QRect> taken;
    for (const auto* child : header.findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) {
        if (!child->isVisible() || child->width() == 0)
            continue;
        const auto where = child->geometry();
        QVERIFY2(header.rect().contains(where), qPrintable(child->objectName()));
        for (const auto& other : std::as_const(taken))
            QVERIFY2(!other.intersects(where), qPrintable(child->objectName()));
        taken.append(where);
        if (const auto* label = qobject_cast<const QLabel*>(child))
            QVERIFY2(label->fontMetrics().horizontalAdvance(label->text()) <= label->width(),
                     qPrintable(child->objectName()));
        else
            QVERIFY2(child->width() >= child->sizeHint().width(), qPrintable(child->objectName()));
    }
}

} // namespace

void GitDiffViewTest::theHeaderFitsANarrowPane_data() {
    QTest::addColumn<bool>("dark");
    QTest::addColumn<qreal>("zoom");
    QTest::addColumn<int>("width");
    // 414 px is the diff's pane in a new 1100 px window.
    QTest::newRow("light") << false << 1.0 << 414;
    QTest::newRow("dark") << true << 1.0 << 414;
    QTest::newRow("light, 80%") << false << 0.8 << 414;
    QTest::newRow("dark, 150%") << true << 1.5 << 414;
    QTest::newRow("narrowest") << false << 1.0 << 0;
}

void GitDiffViewTest::theHeaderFitsANarrowPane() {
    QFETCH(bool, dark);
    QFETCH(qreal, zoom);
    QFETCH(int, width);
    qApp->setStyleSheet({});
    faifocode::GitDiffHeader header;
    header.setFile(longPath, faifocode::GitDiffMode::Unstaged);
    header.setStats(1204, 987);
    header.resize(1000, header.sizeHint().height());
    header.show();
    // Changed while it is on screen, as Settings does.
    auto& appearance = faifo::Appearance::instance();
    appearance.setMode(dark ? faifo::Appearance::Mode::Dark : faifo::Appearance::Mode::Light);
    appearance.setZoom(zoom);
    const auto restore = qScopeGuard([&appearance] {
        appearance.setZoom(1.0);
        appearance.setMode(faifo::Appearance::Mode::System);
    });
    QCoreApplication::processEvents();
    header.resize(width > 0 ? width : header.minimumSizeHint().width(), header.sizeHint().height());
    QCoreApplication::processEvents();
    verifyNothingIsClipped(header);

    for (const auto* name : {"diffOpen", "diffContext", "diffCopy", "diffRefresh"}) {
        const auto* button = header.findChild<QAbstractButton*>(QString::fromLatin1(name));
        QVERIFY(button);
        QVERIFY(button->text().isEmpty());
        QVERIFY(!button->icon().isNull());
        QVERIFY(!button->accessibleName().isEmpty());
        QVERIFY(!button->toolTip().isEmpty());
    }
    const auto* path = header.findChild<QLabel*>(QStringLiteral("diffPath"));
    // Shortened, or left out when a wide font leaves it no room; the tool tip has all of it.
    QVERIFY(path && path->text() != longPath);
    QVERIFY(path->text().isEmpty() || path->text().contains(QChar(0x2026)));
    QCOMPARE(path->toolTip(), longPath);
    QCOMPARE(path->accessibleName(), longPath);
    // The bar is drawn in the theme's own surface.
    const QColor surface = header.grab().toImage().pixelColor(2, 2);
    QCOMPARE(surface.lightness() < 128, dark);

    // Images for review, on request.
    if (const auto captures = qEnvironmentVariable("FAIFOCODE_CAPTURE_DIR"); !captures.isEmpty()) {
        const auto name = QStringLiteral("diff-header-%1.png")
                              .arg(QString::fromLatin1(QTest::currentDataTag()))
                              .remove(QLatin1Char('%'))
                              .replace(QStringLiteral(", "), QStringLiteral("-"));
        QVERIFY(header.grab().save(QDir(captures).filePath(name)));
    }
}

void GitDiffViewTest::theHeaderNamesItsActionsWhenThereIsRoom() {
    qApp->setStyleSheet({});
    faifocode::GitDiffHeader header;
    header.setFile(QStringLiteral("/repo/example.cpp"), faifocode::GitDiffMode::Staged);
    header.setStats(1, 1);
    header.resize(900, header.sizeHint().height());
    header.show();
    QCoreApplication::processEvents();
    verifyNothingIsClipped(header);
    QCOMPARE(header.findChild<QLabel*>(QStringLiteral("diffPath"))->text(),
             QStringLiteral("/repo/example.cpp"));
    QCOMPARE(header.findChild<faifo::Badge*>(QStringLiteral("diffScope"))->text(),
             QStringLiteral("Staged"));
    QCOMPARE(header.findChild<QAbstractButton*>(QStringLiteral("diffOpen"))->text(),
             QStringLiteral("Open File"));

    auto* context = header.findChild<QAbstractButton*>(QStringLiteral("diffContext"));
    QCOMPARE(context->text(), QStringLiteral("Show Context"));
    QSignalSpy hidden(&header, &faifocode::GitDiffHeader::unchangedRowsHiddenChanged);
    context->click();
    QCOMPARE(hidden.size(), 1);
    QCOMPARE(hidden.constFirst().constFirst().toBool(), false);
    QCOMPARE(context->text(), QStringLiteral("Hide Context"));
}

void GitDiffViewTest::codeIsHeavierOnlyWhereTheThemeAsks() {
    QVERIFY(faifocode::registerBundledFonts().contains(QStringLiteral("Porto Faifo Mono")));
    const QString upToMedium =
        faifocode::renamedMonoFamily({QStringLiteral("Regular"), QStringLiteral("Medium")}, "Half");
    QVERIFY(!upToMedium.isEmpty());
    faifocode::GitDiffView view;
    auto settings = faifocode::EditorSettings::defaults();
    settings.fontFamily = upToMedium;
    view.applyEditorSettings(settings);
    auto scheme = faifocode::builtinColorScheme(faifocode::SchemeKind::Light);
    view.setDiff(QStringLiteral("/repo/example.cpp"), faifocode::GitDiffMode::Unstaged,
                 QStringLiteral("@@ -0,0 +1 @@\n+const int value = 1;\n"),
                 faifocode::colorSchemePalette(scheme));
    view.applyColorScheme(scheme);
    auto* table = view.findChild<QTableView*>();
    QVERIFY(table != nullptr);
    const auto heaviest = [&] {
        int weight = 0;
        const auto weights = table->model()->index(1, 3).data(Qt::UserRole + 2).toList();
        for (const QVariant& value : weights)
            weight = qMax(weight, value.toInt());
        return weight;
    };
    QCOMPARE(heaviest(), int(QFont::Normal));
    scheme.syntax[QStringLiteral("keyword")].bold = true;
    view.applyColorScheme(scheme);
    QCOMPARE(heaviest(), int(QFont::Medium));
    // A family with a real Bold uses it, as soon as the settings name it.
    settings.fontFamily = QStringLiteral("Porto Faifo Mono");
    view.applyEditorSettings(settings);
    QCOMPARE(heaviest(), int(QFont::Bold));
}

QTEST_MAIN(GitDiffViewTest)
#include "GitDiffViewTest.moc"
