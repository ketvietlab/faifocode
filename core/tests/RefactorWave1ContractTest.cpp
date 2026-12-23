#include "FaifoAppearance.h"
#include "FaifoProfile.h"
#include "FaifoRecipes.h"
#include "FaifoStyle.h"
#include "FaifoSyntax.h"
#include "FaifoTokens.h"
#include "app/SettingsDialog.h"
#include "git/GitParser.h"
#include "ui/InterfaceZoom.h"
#include "ui/Theme.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDialogButtonBox>
#include <QFontInfo>
#include <QListWidget>
#include <QSettings>
#include <QTemporaryDir>
#include <QToolTip>
#include <QtTest>

#include <cmath>
#include <initializer_list>
#include <utility>

namespace {

QByteArray nulSeparated(const std::initializer_list<QByteArray>& fields) {
    QByteArray output;
    for (const auto& field : fields) {
        output.append(field);
        output.append('\0');
    }
    return output;
}

class SyntheticSettingsPage final : public faifocode::SettingsPage {
  public:
    SyntheticSettingsPage(QString id, QString title, QSettings& storage, QString storageKey,
                          int defaultValue = 0)
        : SettingsPage(std::move(id), std::move(title)), storage_(storage),
          storageKey_(std::move(storageKey)), defaultValue_(defaultValue),
          persistedValue_(storage_.value(storageKey_, defaultValue_).toInt()),
          bufferedValue_(persistedValue_) {}

    [[nodiscard]] bool hasChanges() const override { return bufferedValue_ != persistedValue_; }

    void resetToDefaults() override {
        ++resetCount;
        bufferedValue_ = defaultValue_;
        emit changed();
    }

    void apply() override {
        ++applyCount;
        persistedValue_ = bufferedValue_;
        storage_.setValue(storageKey_, persistedValue_);
        storage_.sync();
    }

    void setBufferedValue(const int value) {
        bufferedValue_ = value;
        emit changed();
    }

    [[nodiscard]] int bufferedValue() const { return bufferedValue_; }

    int resetCount{0};
    int applyCount{0};

  private:
    QSettings& storage_;
    QString storageKey_;
    int defaultValue_{0};
    int persistedValue_{0};
    int bufferedValue_{0};
};

QAbstractButton* findButton(faifocode::SettingsDialog& dialog,
                            const QDialogButtonBox::StandardButton role,
                            const QString& fallbackRole = {}) {
    auto* buttons = dialog.findChild<QWidget*>(QStringLiteral("settingsButtons"));
    if (buttons == nullptr) {
        return nullptr;
    }
    for (auto* button : buttons->findChildren<QAbstractButton*>()) {
        if ((role != QDialogButtonBox::NoButton &&
             button->property("standardButton").toInt() == int(role)) ||
            (!fallbackRole.isEmpty() && button->property("kvRole") == fallbackRole)) {
            return button;
        }
    }
    return nullptr;
}

} // namespace

class RefactorWave1ContractTest final : public QObject {
    Q_OBJECT

  private slots:
    void extensionChangesApplyAndPersistAtOnce();
    void restoreDefaultsAppliesAtOnce();
    void themeChoiceAppliesAndSurvivesClosing();
    void onlyChangedExtensionPagesApply();
    void currentNativePaletteBaseline();
    void themeFollowsKetAppearance();
    void themeInstallsTheKetStyle();
    void interfaceZoomUpdatesKitZoom();
    void parserReadsObservedWorktreeFlags();
};

// Every settings change applies as it is made (Jay, 2026-11-10): there is no draft, Save or
// Cancel, and closing the dialog keeps what was applied.
void RefactorWave1ContractTest::extensionChangesApplyAndPersistAtOnce() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QSettings storage(directory.filePath(QStringLiteral("apply.ini")), QSettings::IniFormat);
    storage.setValue(QStringLiteral("extension/value"), 7);
    storage.sync();

    faifocode::SettingsDialog dialog(faifocode::AppearanceSettings::defaults().editor);
    auto* page = new SyntheticSettingsPage(QStringLiteral("synthetic/apply"),
                                           QStringLiteral("Synthetic apply page"), storage,
                                           QStringLiteral("extension/value"));
    dialog.addPage(page);
    QCOMPARE(page->applyCount, 0);
    page->setBufferedValue(42);

    QCOMPARE(page->applyCount, 1);
    QCOMPARE(storage.value(QStringLiteral("extension/value")).toInt(), 42);
    QVERIFY(findButton(dialog, QDialogButtonBox::Cancel) == nullptr);
    QVERIFY(findButton(dialog, QDialogButtonBox::Save, QStringLiteral("primaryAction")) == nullptr);
}

void RefactorWave1ContractTest::restoreDefaultsAppliesAtOnce() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QSettings storage(directory.filePath(QStringLiteral("reset.ini")), QSettings::IniFormat);
    storage.setValue(QStringLiteral("extension/value"), 17);
    storage.sync();

    faifocode::SettingsDialog dialog(faifocode::AppearanceSettings::defaults().editor);
    auto* page = new SyntheticSettingsPage(QStringLiteral("synthetic/reset"),
                                           QStringLiteral("Synthetic reset page"), storage,
                                           QStringLiteral("extension/value"), 3);
    dialog.addPage(page);

    auto* reset = findButton(dialog, QDialogButtonBox::NoButton, QStringLiteral("settingsReset"));
    QVERIFY(reset != nullptr);
    QCOMPARE(reset->text(), QStringLiteral("Restore defaults"));
    reset->click();

    QCOMPARE(page->resetCount, 1);
    QCOMPARE(page->bufferedValue(), 3);
    QCOMPARE(page->applyCount, 1);
    QCOMPARE(storage.value(QStringLiteral("extension/value")).toInt(), 3);
}

void RefactorWave1ContractTest::themeChoiceAppliesAndSurvivesClosing() {
    faifocode::ThemeManager theme(*qApp);
    theme.setMode(faifocode::ThemeManager::Mode::Light);
    faifocode::SettingsDialog dialog(faifocode::AppearanceSettings::defaults(), theme);

    auto* darkTheme = dialog.findChild<QAbstractButton*>(QStringLiteral("darkThemeCard"));
    QVERIFY(darkTheme != nullptr);
    darkTheme->click();
    QVERIFY(theme.palette().dark);
    QCOMPARE(theme.mode(), faifocode::ThemeManager::Mode::Dark);

    dialog.show();
    QTest::keyClick(&dialog, Qt::Key_Escape);
    QVERIFY(theme.palette().dark);
    QCOMPARE(theme.mode(), faifocode::ThemeManager::Mode::Dark);
}

void RefactorWave1ContractTest::onlyChangedExtensionPagesApply() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QSettings storage(directory.filePath(QStringLiteral("multiple-pages.ini")),
                      QSettings::IniFormat);
    storage.setValue(QStringLiteral("dirty/value"), 1);
    storage.setValue(QStringLiteral("clean/value"), 2);
    storage.sync();

    faifocode::SettingsDialog dialog(faifocode::AppearanceSettings::defaults().editor);
    auto* dirtyPage = new SyntheticSettingsPage(QStringLiteral("synthetic/dirty"),
                                                QStringLiteral("Synthetic dirty page"), storage,
                                                QStringLiteral("dirty/value"));
    auto* cleanPage = new SyntheticSettingsPage(QStringLiteral("synthetic/clean"),
                                                QStringLiteral("Synthetic clean page"), storage,
                                                QStringLiteral("clean/value"));
    dialog.addPage(dirtyPage);
    dialog.addPage(cleanPage);

    auto* navigation = dialog.findChild<QListWidget*>(QStringLiteral("settingsNavigation"));
    QVERIFY(navigation != nullptr);
    QStringList extensionIds;
    for (int row = 0; row < navigation->count(); ++row) {
        const QString id = navigation->item(row)->data(Qt::UserRole).toString();
        if (id.startsWith(QStringLiteral("synthetic/"))) {
            extensionIds.append(id);
        }
    }
    QCOMPARE(extensionIds,
             (QStringList{QStringLiteral("synthetic/dirty"), QStringLiteral("synthetic/clean")}));

    dirtyPage->setBufferedValue(9);
    QCOMPARE(dirtyPage->applyCount, 1);
    QCOMPARE(cleanPage->applyCount, 0);
    QCOMPARE(storage.value(QStringLiteral("dirty/value")).toInt(), 9);
    QCOMPARE(storage.value(QStringLiteral("clean/value")).toInt(), 2);
}

void RefactorWave1ContractTest::themeFollowsKetAppearance() {
    // The mode, a preview and its cancel go through faifo::Appearance, which QML (FaifoTheme),
    // the kit's style and FaifoTerm read; a theme change there reaches the palette.
    faifocode::ThemeManager theme(*qApp);
    auto& appearance = faifo::Appearance::instance();
    QSignalSpy changes(&theme, &faifocode::ThemeManager::themeChanged);

    theme.setMode(faifocode::ThemeManager::Mode::Dark);
    QCOMPARE(appearance.mode(), faifo::Appearance::Mode::Dark);
    QVERIFY(theme.palette().dark);

    theme.previewMode(faifocode::ThemeManager::Mode::Light);
    QCOMPARE(appearance.mode(), faifo::Appearance::Mode::Light);
    QVERIFY(!theme.palette().dark);
    theme.cancelPreview();
    QCOMPARE(appearance.mode(), faifo::Appearance::Mode::Dark);
    QVERIFY(theme.palette().dark);

    theme.setMode(faifocode::ThemeManager::Mode::System);
    QCOMPARE(appearance.mode(), faifo::Appearance::Mode::System);
    QCOMPARE(theme.palette().dark, appearance.dark());

    // Each switch applies once, not again when Appearance reports the same change.
    changes.clear();
    theme.setMode(faifocode::ThemeManager::Mode::Dark);
    QCOMPARE(changes.size(), 1);

    // A change made on faifo::Appearance itself (FaifoTerm, or the system scheme while
    // following it) reaches the palette.
    changes.clear();
    appearance.setMode(faifo::Appearance::Mode::Light);
    QCOMPARE(changes.size(), 1);
    QVERIFY(!theme.palette().dark);
    appearance.setMode(faifo::Appearance::Mode::Dark);
    QCOMPARE(changes.size(), 2);
    QVERIFY(theme.palette().dark);
}

void RefactorWave1ContractTest::interfaceZoomUpdatesKitZoom() {
    faifocode::ThemeManager theme(*qApp);
    auto& appearance = faifo::Appearance::instance();
    QSignalSpy changes(&appearance, &faifo::Appearance::zoomChanged);
    // Every zoom step. Repeat to catch compounded scaling, and preserve the current zoom
    // across theme changes (ADR 0104).
    for (int zoom : {90, 110, 125, 100, 90, 110, 100}) {
        theme.setInterfaceScale(14, zoom);
        QCOMPARE(appearance.zoom(), zoom / 100.0);
        QCOMPARE(changes.size(), 1);
        QCOMPARE(QToolTip::font().pixelSize(), qRound(13.0 * zoom / 100));
        QCOMPARE(qApp->font().pixelSize(), qRound(14.0 * zoom / 100));
        theme.setMode(faifocode::ThemeManager::Mode::Dark);
        QCOMPARE(appearance.zoom(), zoom / 100.0);
        theme.setMode(faifocode::ThemeManager::Mode::Light);
        QCOMPARE(appearance.zoom(), zoom / 100.0);
        theme.setInterfaceScale(14, zoom);
        QCOMPARE(changes.size(), 1);
        changes.clear();
    }
    // A surface restyling on the application font change already reads the new zoom; the
    // kit's zoomChanged comes after it.
    struct FontChangeProbe final : QWidget {
        int seen = 0;
        bool event(QEvent* event) override {
            if (event->type() == QEvent::ApplicationFontChange ||
                event->type() == QEvent::FontChange)
                seen = faifocode::InterfaceZoomMetrics::current();
            return QWidget::event(event);
        }
    } probe;
    probe.show();
    theme.setInterfaceScale(14, 125);
    QCOMPARE(probe.seen, 125);
    QCOMPARE(faifocode::InterfaceZoomMetrics::current(), 125);
    theme.setInterfaceScale(14, 90);
    QCOMPARE(probe.seen, 90);

    // The interface size sets the application text at the zoom and leaves the chrome.
    theme.setInterfaceScale(16, 125);
    changes.clear();
    theme.setInterfaceScale(13, 125);
    QVERIFY(changes.isEmpty());
    QCOMPARE(appearance.zoom(), 1.25);
    QCOMPARE(theme.interfaceTextPixels(), 16);
    QCOMPARE(qApp->font().pixelSize(), 16);
    theme.setInterfaceScale(14, 100);
}

void RefactorWave1ContractTest::themeInstallsTheKetStyle() {
    // FaifoCode metrics (code at 14 px) and the kit's style: it keeps the application and
    // tooltip palettes on faifo::Appearance, and draws menus, tooltips and tab bars, which the
    // stylesheet leaves to it.
    faifocode::ThemeManager theme(*qApp);
    QCOMPARE(faifo::Profile::current().codePixels, 14.0);
    for (const auto mode :
         {faifocode::ThemeManager::Mode::Dark, faifocode::ThemeManager::Mode::Light}) {
        theme.setMode(mode);
        const QPalette expected = faifo::Style::paletteFor(faifo::Appearance::instance().theme());
        QCOMPARE(qApp->palette().color(QPalette::Window), expected.color(QPalette::Window));
        QCOMPARE(qApp->palette().color(QPalette::Highlight), expected.color(QPalette::Highlight));
        QCOMPARE(QToolTip::palette().color(QPalette::ToolTipBase),
                 expected.color(QPalette::ToolTipBase));
        // A theme switch rewrites the stylesheet, which drops per-class fonts.
        QCOMPARE(QToolTip::font().pixelSize(),
                 qRound(faifo::Appearance::instance().scaled(
                     faifo::tooltipRecipe(faifo::Appearance::instance().theme()).fontPixels)));
    }
    // Tooltips keep the kit's font size from the start, not only after a theme change, and
    // after the interface size changes.
    const auto tooltipPixels = [] {
        return qRound(faifo::Appearance::instance().scaled(
            faifo::tooltipRecipe(faifo::Appearance::instance().theme()).fontPixels));
    };
    // The label a tooltip shows: the stylesheet's base QWidget size must not reach it.
    const auto shownTooltipPixels = [&] {
        QWidget anchor;
        anchor.resize(80, 40);
        anchor.show();
        QToolTip::showText(anchor.mapToGlobal(QPoint(10, 10)), QStringLiteral("Tip"), &anchor);
        // On Windows the label is parented to the screen's desktop widget, so it is not a
        // top-level widget there.
        int pixels = -1;
        for (QWidget* widget : QApplication::allWidgets()) {
            if (widget->inherits("QTipLabel") && widget->isVisible()) {
                widget->ensurePolished();
                pixels = QFontInfo(widget->font()).pixelSize();
            }
        }
        QToolTip::hideText();
#if defined(Q_OS_WIN)
        // The offscreen platform on Windows shows no tooltip at all; the size it would have is
        // still checked through QToolTip::font() and tooltipFontPixels().
        if (pixels < 0)
            return tooltipPixels();
#endif
        return pixels;
    };
    {
        // A clean start: the application has no stylesheet yet, as in main().
        qApp->setStyleSheet(QString());
        faifocode::ThemeManager fresh(*qApp);
        QCOMPARE(QToolTip::font().pixelSize(), tooltipPixels());
        QCOMPARE(shownTooltipPixels(), tooltipPixels());
        fresh.setInterfaceScale(fresh.interfaceFontSizePixels(), 125);
        QCOMPARE(QToolTip::font().pixelSize(), tooltipPixels());
        QCOMPARE(shownTooltipPixels(), tooltipPixels());
        QCOMPARE(faifocode::tooltipFontPixels(), tooltipPixels());
        // On a system theme change Qt puts the platform's tooltip palette over the kit's and then
        // sends ThemeChange; the kit's ink has to be back on the panel after it.
        QPalette platformTooltips = QToolTip::palette();
        platformTooltips.setColor(QPalette::ToolTipText, Qt::black);
        QToolTip::setPalette(platformTooltips);
        QEvent themeChange(QEvent::ThemeChange);
        QApplication::sendEvent(qApp, &themeChange);
        QCOMPARE(QToolTip::palette().color(QPalette::ToolTipText),
                 faifo::tooltipRecipe(faifo::Appearance::instance().theme()).text);
    }
    const QString styleSheet = qApp->styleSheet();
    for (const char* selector : {"QMenu {", "QMenu::item", "QTabBar::tab"}) {
        QVERIFY2(!styleSheet.contains(QLatin1String(selector)), selector);
    }
    // The tooltip rule sets only the size; the kit's style still draws the panel.
    const qsizetype tooltipRule = styleSheet.indexOf(QLatin1String("QToolTip {"));
    QVERIFY(tooltipRule >= 0);
    const QString tooltipBody = styleSheet.mid(
        tooltipRule, styleSheet.indexOf(QLatin1Char('}'), tooltipRule) - tooltipRule);
    QVERIFY(!tooltipBody.contains(QLatin1String("background")));
    QVERIFY(!tooltipBody.contains(QLatin1String("border")));
    QVERIFY(!tooltipBody.contains(QLatin1String("padding")));
}

void RefactorWave1ContractTest::currentNativePaletteBaseline() {
    faifocode::ThemeManager theme(*qApp);
    const auto token = [](const char* name, const faifo::Theme ketTheme) {
        return faifo::Tokens::color(QString::fromLatin1(name), ketTheme).name().toUpper();
    };

    // Every role comes from a Két DS token (or the kit's syntax recipe), not a literal.
    theme.setMode(faifocode::ThemeManager::Mode::Light);
    const auto light = theme.palette();
    QVERIFY(!light.dark);
    QCOMPARE(light.pageBackground, token("page-bg", faifo::Theme::Light));
    QCOMPARE(light.panelBackground, token("panel-bg", faifo::Theme::Light));
    QCOMPARE(light.textMain, token("text-main", faifo::Theme::Light));
    QCOMPARE(light.accent, token("accent", faifo::Theme::Light));
    QCOMPARE(light.info, token("info", faifo::Theme::Light));
    QCOMPARE(light.actionPrimaryInk, token("action-primary-ink", faifo::Theme::Light));
    QCOMPARE(light.syntaxKeyword,
             faifo::syntaxRecipe(faifo::Theme::Light).keyword.name().toUpper());
    QVERIFY(light.syntaxKeyword != light.syntaxType);
    QVERIFY(light.syntaxNumber != light.syntaxKeyword);
    QVERIFY(!light.focus.isEmpty());
    QVERIFY(!light.danger.isEmpty());

    theme.setMode(faifocode::ThemeManager::Mode::Dark);
    const auto dark = theme.palette();
    QVERIFY(dark.dark);
    QCOMPARE(dark.pageBackground, token("page-bg", faifo::Theme::Dark));
    QCOMPARE(dark.panelBackground, token("panel-bg", faifo::Theme::Dark));
    QCOMPARE(dark.accent, token("accent", faifo::Theme::Dark));
    QCOMPARE(dark.textMain, token("text-main", faifo::Theme::Dark));
    QCOMPARE(dark.info, token("info", faifo::Theme::Dark));
    // Translucent dark borders are composited over the panel: opaque #RRGGBB.
    QCOMPARE(dark.border.size(), 7);
    QVERIFY(dark.border != dark.panelBackground);
    QVERIFY(!dark.positive.isEmpty());
    QVERIFY(!dark.warning.isEmpty());
    QVERIFY(!dark.syntaxString.isEmpty());
    QVERIFY(dark.syntaxKeyword != dark.syntaxNumber);

    // Code on the editor's panel reads at 4.5:1 (WCAG AA for 12 px text) in both themes.
    const auto luminance = [](const QColor& c) {
        const auto linear = [](qreal v) {
            return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * linear(c.redF()) + 0.7152 * linear(c.greenF()) + 0.0722 * linear(c.blueF());
    };
    for (const auto& palette : {light, dark}) {
        const qreal panel = luminance(QColor(palette.panelBackground));
        for (const QString& role :
             {palette.syntaxKeyword, palette.syntaxString, palette.syntaxNumber, palette.syntaxType,
              palette.syntaxComment, palette.syntaxAttribute}) {
            const qreal a = luminance(QColor(role));
            const qreal ratio = (qMax(a, panel) + 0.05) / (qMin(a, panel) + 0.05);
            QVERIFY2(ratio >= 4.5, qPrintable(QStringLiteral("%1 on %2 is %3:1")
                                                  .arg(role, palette.panelBackground)
                                                  .arg(ratio)));
        }
    }
}

void RefactorWave1ContractTest::parserReadsObservedWorktreeFlags() {
    const QByteArray output = nulSeparated({
        "worktree /repo",
        "HEAD 11111111",
        "branch refs/heads/main",
        "",
        "worktree /repo-feature",
        "HEAD 22222222",
        "branch refs/heads/feature/public-contract",
        "locked integration review",
        "",
        "worktree /repo-detached",
        "HEAD 33333333",
        "detached",
        "prunable gitdir file points to non-existent location",
        "",
        "worktree /repo-bare",
        "bare",
        "unknown optional-field",
        "",
        "HEAD malformed-record-without-worktree",
        "",
    });

    const auto worktrees = faifocode::git_parser::parseWorktrees(output, QStringLiteral("/repo"));
    QCOMPARE(worktrees.size(), 4);

    QVERIFY(worktrees.at(0).current);
    QCOMPARE(worktrees.at(0).branch, QStringLiteral("main"));

    QCOMPARE(worktrees.at(1).branch, QStringLiteral("feature/public-contract"));
    QCOMPARE(worktrees.at(1).lockReason, QStringLiteral("integration review"));

    QVERIFY(worktrees.at(2).detached);
    QVERIFY(worktrees.at(2).prunable);
    QVERIFY(worktrees.at(2).branch.isEmpty());

    QVERIFY(worktrees.at(3).bare);
    QVERIFY(worktrees.at(3).head.isEmpty());
    QVERIFY(worktrees.at(3).branch.isEmpty());
}

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    QTemporaryDir settingsDirectory;
    if (!settingsDirectory.isValid()) {
        return 1;
    }
    QCoreApplication::setOrganizationName(QStringLiteral("SyntheticWave1Tests"));
    QCoreApplication::setApplicationName(QStringLiteral("RefactorWave1ContractTest"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDirectory.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settingsDirectory.path());
    RefactorWave1ContractTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "RefactorWave1ContractTest.moc"
