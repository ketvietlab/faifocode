#include "app/SettingsDialog.h"
#include "FaifoAppearance.h"
#include "FaifoEmptyState.h"
#include "FaifoRecipes.h"
#include "FaifoSegmentedControl.h"
#include "FaifoSelect.h"
#include "app/SettingsWorkspace.h"
#include "ui/BundledFonts.h"
#include "ui/Theme.h"
#include <QLabel>
#include <QRawFont>

#include "app/PixelSelect.h"
#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QListWidget>
#include <QPointer>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

namespace {

class TestSettingsPage final : public faifocode::SettingsPage {
  public:
    TestSettingsPage(QString id = QStringLiteral("test"),
                     QString title = QStringLiteral("Test page"), QWidget* parent = nullptr)
        : SettingsPage(std::move(id), std::move(title), parent) {}

    [[nodiscard]] bool hasChanges() const override {
        if (probe != nullptr)
            ++*probe;
        return dirty;
    }
    void apply() override {
        ++applyCount;
        dirty = false;
    }

    void markDirty() {
        dirty = true;
        emit changed();
    }

    bool dirty{false};
    int applyCount{0};
    int* probe{nullptr};
};

// Pro's Settings page: a registered page shown as a section of the workspace, below the
// dialog's own controls.
class TestWorkspace final : public faifocode::SettingsWorkspace {
  public:
    TestWorkspace(faifocode::SettingsDialog* dialog, QWidget* page)
        : SettingsWorkspace(dialog, QStringLiteral("⌘ ,"), QStringLiteral("Porto Faifo Sans")) {
        addSection(QStringLiteral("Test"), QStringLiteral("test"), page);
    }
};

} // namespace

class SettingsDialogTest final : public QObject {
    Q_OBJECT

  private slots:
    void editsAndResetsTypography();
    void pixelSelectPreservesRangeAndKeyboardSelection();
    void defaultFontResolvesWithoutPlatformFallback();
    void kitLabelsKeepRecipeFontsAcrossThemeChanges();
    void persistsAndNormalizesAppearance();
    void migratesTheLegacyInterfaceSize();
    void appliesThemeSelectionAtOnce();
    void reselectsAThemeAnotherWindowChanged();
    void extensionPagesApplyAtOnce();
    void appearanceChangesApplyAtOnce();
    void zoomAndInterfaceSizeApplyApart();
    void validatesPageRegistrationWithoutTransferringFailedOwnership();
    void ordersAndSelectsRegisteredPagesByStableIdentity();
    void removesDestroyedPageAndFallsBackToGeneral();
    void zoomDuringExtensionRebuildKeepsNavigationAlive();
    void closingTheWorkspaceLeavesTheDialogQuiet();
};

void SettingsDialogTest::kitLabelsKeepRecipeFontsAcrossThemeChanges() {
    faifocode::ThemeManager theme(*qApp);
    faifo::EmptyState empty({}, "Title", "Message");
    const auto title = [&empty] {
        for (auto* label : empty.findChildren<QLabel*>())
            if (label->text() == "Title")
                return label;
        return static_cast<QLabel*>(nullptr);
    }();
    QVERIFY(title);
    empty.show();
    for (const auto mode :
         {faifocode::ThemeManager::Mode::Light, faifocode::ThemeManager::Mode::Dark}) {
        theme.setMode(mode);
        theme.previewMode(mode);
        theme.cancelPreview();
        for (int zoom : {100, 150, 100}) {
            theme.setInterfaceScale(14, zoom);
            QCoreApplication::processEvents();
            const auto recipe = faifo::emptyStateRecipe(faifo::Appearance::instance().theme());
            QCOMPARE(title->font().pixelSize(), qRound(recipe.titlePixels * zoom / 100.0));
            QCOMPARE(int(title->font().weight()), recipe.titleWeight);
        }
    }
}

void SettingsDialogTest::pixelSelectPreservesRangeAndKeyboardSelection() {
    faifocode::ThemeManager theme(*qApp);
    faifocode::PixelSelect field;
    field.setRange(8, 32);
    field.setValue(17);
    field.show();
    auto* select = field.findChild<faifo::Select*>();
    QVERIFY(select);
    QCOMPARE(select->currentText(), QStringLiteral("17 px"));
    QSignalSpy changes(&field, &faifocode::PixelSelect::valueChanged);
    select->setFocus();
    QTest::keyClick(select, Qt::Key_Down);
    QCOMPARE(field.value(), 18);
    QCOMPARE(changes.count(), 1);
    field.setMinimum(20);
    QCOMPARE(field.value(), 20);
    QCOMPARE(changes.count(), 2);
    field.setMinimum(8);
    QCOMPARE(field.value(), 20);
    QCOMPARE(changes.count(), 2);
    field.setValue(19);
    QCOMPARE(select->currentText(), QStringLiteral("19 px"));
    field.setValue(100);
    QCOMPARE(field.value(), 32);
}

void SettingsDialogTest::defaultFontResolvesWithoutPlatformFallback() {
    faifocode::registerBundledFonts();
    faifocode::ThemeManager theme(*qApp);
    auto settings = faifocode::EditorSettings::defaults();
    QCOMPARE(QRawFont::fromFont(settings.font()).familyName(), QStringLiteral("Porto Faifo Mono"));
    QCOMPARE(QRawFont::fromFont(settings.font()).styleName(), QStringLiteral("Regular"));
    // KÉT Sans Mono, the code font of older builds, under either saved spelling.
    for (const auto* retired : {"KÉT Sans Mono", "KET Sans Mono"}) {
        settings.fontFamily = QString::fromUtf8(retired);
        QCOMPARE(settings.normalized().fontFamily, QStringLiteral("Porto Faifo Mono"));
        QCOMPARE(QRawFont::fromFont(settings.font()).familyName(),
                 QStringLiteral("Porto Faifo Mono"));
    }
    settings.fontFamily = QStringLiteral("Custom mono family");
    QCOMPARE(settings.normalized().fontFamily, settings.fontFamily);
}

void SettingsDialogTest::editsAndResetsTypography() {
    auto initial = faifocode::EditorSettings::defaults();
    initial.fontSizePixels = 15;
    initial.lineHeightPixels = 28;
    faifocode::SettingsDialog dialog(initial);

    auto* fontBox = dialog.findChild<QComboBox*>(QStringLiteral("editorFontFamily"));
    auto* fontSizeBox = dialog.findChild<faifocode::PixelSelect*>(QStringLiteral("editorFontSize"));
    auto* lineHeightBox =
        dialog.findChild<faifocode::PixelSelect*>(QStringLiteral("editorLineHeight"));
    auto* interfaceSizeBox =
        dialog.findChild<faifocode::PixelSelect*>(QStringLiteral("interfaceFontSize"));
    QVERIFY(fontBox != nullptr);
    QVERIFY(fontSizeBox != nullptr);
    QVERIFY(lineHeightBox != nullptr);
    QVERIFY(interfaceSizeBox != nullptr);
    // Terminal and Markdown sizes have no controls; they follow the editor and the interface.
    for (const auto* name :
         {"terminalFontSize", "terminalLineHeight", "previewFontSize", "previewLineHeight"})
        QVERIFY(dialog.findChild<faifocode::PixelSelect*>(QString::fromLatin1(name)) == nullptr);
    QCOMPARE(fontBox->property("fontListLoaded").toBool(), false);
    QCOMPARE(fontBox->count(), 1);
    QCOMPARE(fontSizeBox->value(), 15);
    QCOMPARE(lineHeightBox->value(), 28);

    fontSizeBox->setValue(17);
    lineHeightBox->setValue(31);
    interfaceSizeBox->setValue(16);
    QCOMPARE(dialog.settings().fontSizePixels, 17);
    QCOMPARE(dialog.settings().lineHeightPixels, 31);
    QCOMPARE(dialog.appearanceSettings().interfaceFontSizePixels, 16);
    QCOMPARE(dialog.appearanceSettings().terminal, (faifocode::TextTypographySettings{17, 31}));
    // One pixel over the interface, at the 15/26 rhythm: 17 px on 29 px.
    QCOMPARE(dialog.appearanceSettings().preview, (faifocode::TextTypographySettings{17, 29}));

    fontBox->showPopup();
    QCOMPARE(fontBox->property("fontListLoaded").toBool(), true);
    QVERIFY(fontBox->count() >= 1);
    fontBox->hidePopup();

    QAbstractButton* resetButton = nullptr;
    for (auto* button : dialog.findChildren<QAbstractButton*>()) {
        if (button->property("kvRole") == QStringLiteral("settingsReset")) {
            resetButton = button;
            break;
        }
    }
    QVERIFY(resetButton != nullptr);
    resetButton->click();
    const auto resetSettings = dialog.settings();
    const auto defaults = faifocode::EditorSettings::defaults();
    QCOMPARE(resetSettings.fontSizePixels, defaults.fontSizePixels);
    QCOMPARE(resetSettings.lineHeightPixels, defaults.lineHeightPixels);
    QCOMPARE(dialog.appearanceSettings(), faifocode::AppearanceSettings::defaults());
    if (fontBox->count() > 0) {
        QCOMPARE(resetSettings.fontFamily, defaults.fontFamily);
    }
}

void SettingsDialogTest::persistsAndNormalizesAppearance() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QSettings storage(directory.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat);
    auto settings = faifocode::AppearanceSettings::defaults();
    QCOMPARE(settings.editor.fontFamily, QStringLiteral("Porto Faifo Mono"));
    QCOMPARE(settings.editor.fontSizePixels, 14);
    settings.interfaceFontSizePixels = 99;
    settings.interfaceZoomPercent = 113;
    settings.editor.fontSizePixels = 18;
    settings.editor.lineHeightPixels = 17;
    settings.terminal = {16, 12};
    settings.preview = {17, 31};
    settings.terminalFontFamily = QStringLiteral("  Menlo  ");
    settings.save(storage);
    storage.sync();

    const auto loaded = faifocode::AppearanceSettings::load(storage);
    QCOMPARE(loaded.interfaceFontSizePixels,
             faifocode::AppearanceSettings::maximumInterfaceFontSizePixels);
    QCOMPARE(loaded.interfaceZoomPercent, 110);
    QCOMPARE(loaded.editor.fontSizePixels, 18);
    QCOMPARE(loaded.editor.lineHeightPixels, 18);
    // Stored terminal and preview sizes are not read: they follow the editor and interface.
    QCOMPARE(loaded.terminal, (faifocode::TextTypographySettings{18, 18}));
    // 17 px at the 110% zoom.
    QCOMPARE(loaded.preview, (faifocode::TextTypographySettings{19, qRound(19 * 26.0 / 15.0)}));
    QCOMPARE(faifocode::AppearanceSettings::defaults().preview,
             (faifocode::TextTypographySettings{15, 26}));
    QCOMPARE(faifocode::AppearanceSettings::defaults().terminal,
             (faifocode::TextTypographySettings{14, 24}));
    QCOMPARE(loaded.terminalFontFamily, QStringLiteral("Menlo"));

    // The dialog has no terminal font picker, so saving it keeps the stored family.
    faifocode::ThemeManager theme(*qApp);
    faifocode::SettingsDialog dialog(loaded, theme);
    QCOMPARE(dialog.appearanceSettings().terminalFontFamily, QStringLiteral("Menlo"));
}

void SettingsDialogTest::appliesThemeSelectionAtOnce() {
    QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodeTests"));
    QCoreApplication::setApplicationName(QStringLiteral("SettingsDialogTest"));
    faifocode::ThemeManager theme(*qApp);
    theme.setMode(faifocode::ThemeManager::Mode::Light);
    faifocode::SettingsDialog dialog(faifocode::AppearanceSettings::defaults(), theme);
    int saved = 0;
    connect(&dialog, &faifocode::SettingsDialog::appearanceSettingsSaved, &dialog,
            [&saved](const faifocode::AppearanceSettings&) { ++saved; });

    auto* darkTheme = dialog.findChild<QAbstractButton*>(QStringLiteral("darkThemeCard"));
    QVERIFY(darkTheme != nullptr);
    darkTheme->click();
    QVERIFY(theme.palette().dark);
    QCOMPARE(theme.mode(), faifocode::ThemeManager::Mode::Dark);
    // There is nothing to save or cancel: closing keeps the chosen theme.
    QVERIFY(dialog.findChild<QAbstractButton*>(QStringLiteral("settingsSaveButton")) == nullptr);
    QVERIFY(dialog.findChild<QAbstractButton*>(QStringLiteral("settingsCancelButton")) == nullptr);
    dialog.show();
    QTest::keyClick(&dialog, Qt::Key_Escape);
    QCOMPARE(theme.mode(), faifocode::ThemeManager::Mode::Dark);
    // The theme is not an appearance field, and opening the dialog saved nothing.
    QCOMPARE(saved, 0);
}

// Two windows open on Light: after the second picks Dark, the first follows and can pick
// Light again.
void SettingsDialogTest::reselectsAThemeAnotherWindowChanged() {
    faifocode::ThemeManager theme(*qApp);
    theme.setMode(faifocode::ThemeManager::Mode::Light);
    faifocode::SettingsDialog first(faifocode::AppearanceSettings::defaults(), theme);
    faifocode::SettingsDialog second(faifocode::AppearanceSettings::defaults(), theme);
    auto* firstLight = first.findChild<QAbstractButton*>(QStringLiteral("lightThemeCard"));
    auto* firstDark = first.findChild<QAbstractButton*>(QStringLiteral("darkThemeCard"));
    auto* secondDark = second.findChild<QAbstractButton*>(QStringLiteral("darkThemeCard"));
    QVERIFY(firstLight && firstDark && secondDark);
    QVERIFY(firstLight->isChecked());

    secondDark->click();
    QCOMPARE(theme.mode(), faifocode::ThemeManager::Mode::Dark);
    QVERIFY(firstDark->isChecked());
    QVERIFY(!firstLight->isChecked());

    firstLight->click();
    QCOMPARE(theme.mode(), faifocode::ThemeManager::Mode::Light);
    QVERIFY(!theme.palette().dark);
}

void SettingsDialogTest::extensionPagesApplyAtOnce() {
    faifocode::SettingsDialog dialog(faifocode::EditorSettings::defaults());
    auto* page = new TestSettingsPage;
    dialog.addPage(page);
    QCOMPARE(page->applyCount, 0);
    page->markDirty();
    QCOMPARE(page->applyCount, 1);
}

void SettingsDialogTest::appearanceChangesApplyAtOnce() {
    faifocode::SettingsDialog dialog(faifocode::EditorSettings::defaults());
    QList<faifocode::AppearanceSettings> saved;
    connect(&dialog, &faifocode::SettingsDialog::appearanceSettingsSaved, &dialog,
            [&saved](const faifocode::AppearanceSettings& settings) { saved.append(settings); });
    auto* size = dialog.findChild<faifocode::PixelSelect*>(QStringLiteral("editorFontSize"));
    QVERIFY(size != nullptr);
    size->setValue(size->value() + 2);
    QCOMPARE(saved.size(), 1);
    QCOMPARE(saved.constLast().editor.fontSizePixels, size->value());
    // The same value again applies nothing.
    size->setValue(size->value());
    QCOMPARE(saved.size(), 1);
}

void SettingsDialogTest::migratesTheLegacyInterfaceSize() {
    // Before ADR 0104 the interface pixels were the zoom: Small 12, Medium 14, Large 16, and
    // Lite's numeric values between. Each maps to the nearest zoom step at 14 px.
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QList<std::pair<int, int>> cases{{12, 90},  {13, 90},  {14, 100}, {15, 110},
                                           {16, 110}, {18, 125}, {24, 125}, {8, 90}};
    for (const auto& [pixels, zoom] : cases) {
        QSettings storage(directory.filePath(QStringLiteral("legacy-%1.ini").arg(pixels)),
                          QSettings::IniFormat);
        storage.setValue(QStringLiteral("appearance/interfaceFontSizePixels"), pixels);
        const auto loaded = faifocode::AppearanceSettings::load(storage);
        QCOMPARE(loaded.interfaceZoomPercent, zoom);
        QCOMPARE(loaded.interfaceFontSizePixels, 14);
        // Saved once, the zoom is read as it is and the size is no longer a zoom.
        loaded.save(storage);
        storage.setValue(QStringLiteral("appearance/interfaceFontSizePixels"), 16);
        const auto again = faifocode::AppearanceSettings::load(storage);
        QCOMPARE(again.interfaceZoomPercent, zoom);
        QCOMPARE(again.interfaceFontSizePixels, 16);
    }
    QSettings fresh(directory.filePath(QStringLiteral("fresh.ini")), QSettings::IniFormat);
    QCOMPARE(faifocode::AppearanceSettings::load(fresh), faifocode::AppearanceSettings::defaults());
    QCOMPARE(faifocode::AppearanceSettings::defaults().interfaceZoomPercent, 100);
}

void SettingsDialogTest::zoomAndInterfaceSizeApplyApart() {
    faifocode::SettingsDialog dialog(faifocode::EditorSettings::defaults());
    QList<faifocode::AppearanceSettings> saved;
    connect(&dialog, &faifocode::SettingsDialog::appearanceSettingsSaved, &dialog,
            [&saved](const faifocode::AppearanceSettings& settings) { saved.append(settings); });
    auto* zoom = dialog.findChild<faifo::SegmentedControl*>(QStringLiteral("interfaceZoom"));
    auto* size = dialog.findChild<faifocode::PixelSelect*>(QStringLiteral("interfaceFontSize"));
    QVERIFY(zoom != nullptr);
    QVERIFY(size != nullptr);
    QCOMPARE(zoom->options(), (QStringList{"90%", "100%", "110%", "125%"}));
    QCOMPARE(zoom->currentIndex(), 1);
    QVERIFY(!size->isHidden());
    QCOMPARE(size->minimum(), 13);
    QCOMPARE(size->maximum(), 16);

    zoom->setCurrentIndex(3);
    QCOMPARE(saved.size(), 1);
    QCOMPARE(saved.constLast().interfaceZoomPercent, 125);
    QCOMPARE(saved.constLast().interfaceFontSizePixels, 14);
    // Markdown follows the interface size at the zoom: 15 px at 125%.
    QCOMPARE(saved.constLast().preview.fontSizePixels, 19);
    size->setValue(16);
    QCOMPARE(saved.size(), 2);
    QCOMPARE(saved.constLast().interfaceZoomPercent, 125);
    QCOMPARE(saved.constLast().interfaceFontSizePixels, 16);

    // A dialog opens on the saved zoom.
    faifocode::ThemeManager theme(*qApp);
    faifocode::SettingsDialog opened(faifocode::AppearanceSettings{.interfaceZoomPercent = 90},
                                     theme);
    QCOMPARE(
        opened.findChild<faifo::SegmentedControl*>(QStringLiteral("interfaceZoom"))->currentIndex(),
        0);
}

void SettingsDialogTest::validatesPageRegistrationWithoutTransferringFailedOwnership() {
    faifocode::SettingsDialog dialog(faifocode::EditorSettings::defaults());
    QCOMPARE(dialog.registerPage({{}, nullptr}),
             faifocode::SettingsRegistrationResult::MissingPage);

    auto* invalid = new TestSettingsPage(QStringLiteral("Bad//Id"), QStringLiteral("Invalid"));
    QCOMPARE(dialog.registerPage({{invalid->id(), invalid->title(), {}, 0}, invalid}),
             faifocode::SettingsRegistrationResult::InvalidId);
    QVERIFY(invalid->parent() == nullptr);
    delete invalid;

    auto* reserved = new TestSettingsPage(QStringLiteral("general"), QStringLiteral("General"));
    QCOMPARE(dialog.registerPage({{reserved->id(), reserved->title(), {}, 0}, reserved}),
             faifocode::SettingsRegistrationResult::DuplicateId);
    QVERIFY(reserved->parent() == nullptr);
    delete reserved;

    auto* mismatch =
        new TestSettingsPage(QStringLiteral("private/archive"), QStringLiteral("Archived"));
    QCOMPARE(dialog.registerPage({{mismatch->id(), QStringLiteral("Other"), {}, 0}, mismatch}),
             faifocode::SettingsRegistrationResult::MetadataMismatch);
    QVERIFY(mismatch->parent() == nullptr);
    delete mismatch;

    QWidget owner;
    auto* parented =
        new TestSettingsPage(QStringLiteral("private/owned"), QStringLiteral("Owned"), &owner);
    QCOMPARE(dialog.registerPage({{parented->id(), parented->title(), {}, 0}, parented}),
             faifocode::SettingsRegistrationResult::AlreadyParented);

    auto* page =
        new TestSettingsPage(QStringLiteral("private/archive"), QStringLiteral("Archived"));
    QCOMPARE(dialog.registerPage({{page->id(), page->title(), {}, 10}, page}),
             faifocode::SettingsRegistrationResult::Registered);
    QVERIFY(page->parent() != nullptr);
    QCOMPARE(dialog.registerPage({{page->id(), page->title(), {}, 10}, page}),
             faifocode::SettingsRegistrationResult::PointerAlreadyRegistered);

    auto* duplicate =
        new TestSettingsPage(QStringLiteral("private/archive"), QStringLiteral("Duplicate"));
    QCOMPARE(dialog.registerPage({{duplicate->id(), duplicate->title(), {}, 0}, duplicate}),
             faifocode::SettingsRegistrationResult::DuplicateId);
    QVERIFY(duplicate->parent() == nullptr);
    delete duplicate;
}

void SettingsDialogTest::ordersAndSelectsRegisteredPagesByStableIdentity() {
    faifocode::SettingsDialog dialog(faifocode::EditorSettings::defaults());
    auto* later = new TestSettingsPage(QStringLiteral("private/later"), QStringLiteral("Later"));
    auto* first = new TestSettingsPage(QStringLiteral("private/first"), QStringLiteral("First"));
    auto* tied = new TestSettingsPage(QStringLiteral("private/tied"), QStringLiteral("Tied"));
    QCOMPARE(dialog.registerPage({{later->id(), later->title(), {}, 20}, later}),
             faifocode::SettingsRegistrationResult::Registered);
    QCOMPARE(dialog.registerPage({{first->id(), first->title(), {}, -1}, first}),
             faifocode::SettingsRegistrationResult::Registered);
    QCOMPARE(dialog.registerPage({{tied->id(), tied->title(), {}, 20}, tied}),
             faifocode::SettingsRegistrationResult::Registered);

    auto* navigation = dialog.findChild<QListWidget*>();
    QVERIFY(navigation != nullptr);
    QCOMPARE(navigation->count(), 5);
    QCOMPARE(navigation->item(2)->data(Qt::UserRole).toString(), QStringLiteral("private/first"));
    QCOMPARE(navigation->item(3)->data(Qt::UserRole).toString(), QStringLiteral("private/later"));
    QCOMPARE(navigation->item(4)->data(Qt::UserRole).toString(), QStringLiteral("private/tied"));
    QVERIFY(dialog.selectPage(QStringLiteral("private/tied")));
    QCOMPARE(dialog.selectedPageId(), QStringLiteral("private/tied"));
    QVERIFY(!dialog.selectPage(QStringLiteral("missing")));
    QCOMPARE(dialog.selectedPageId(), QStringLiteral("private/tied"));
}

void SettingsDialogTest::removesDestroyedPageAndFallsBackToGeneral() {
    faifocode::SettingsDialog dialog(faifocode::EditorSettings::defaults());
    auto* page =
        new TestSettingsPage(QStringLiteral("private/archive"), QStringLiteral("Archived"));
    QCOMPARE(dialog.registerPage({{page->id(), page->title(), {}, 0}, page}),
             faifocode::SettingsRegistrationResult::Registered);
    QVERIFY(dialog.selectPage(page->id()));
    delete page;
    QCOMPARE(dialog.selectedPageId(), QStringLiteral("appearance"));
    QVERIFY(!dialog.selectPage(QStringLiteral("private/archive")));
}

void SettingsDialogTest::zoomDuringExtensionRebuildKeepsNavigationAlive() {
    faifocode::ThemeManager theme(*qApp);
    faifocode::SettingsDialog dialog(faifocode::AppearanceSettings{}, theme);
    for (int i = 0; i < 12; ++i) {
        auto* page = new TestSettingsPage(QStringLiteral("page-%1").arg(i));
        dialog.addPage(page);
        // Deliberately do not drain DeferredDelete before changing the global zoom.
        theme.setInterfaceScale(14, i % 2 == 0 ? 125 : 100);
        QVERIFY(dialog.selectPage(page->id()));
        QCOMPARE(dialog.selectedPageId(), page->id());
    }
    theme.setInterfaceScale(14, 100);
    auto* navigation = dialog.findChild<QListWidget*>("settingsNavigation");
    QCOMPARE(navigation->count(), 14);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    theme.setInterfaceScale(14, 110);
    QVERIFY(dialog.selectPage("page-0"));
    QCOMPARE(dialog.selectedPageId(), QStringLiteral("page-0"));
}

// Closing the Settings page deleted its sections, the dialog's moved controls among them, before
// the dialog; a section page's destruction then applied the deleted controls (0.1.56 crash).
void SettingsDialogTest::closingTheWorkspaceLeavesTheDialogQuiet() {
    faifocode::ThemeManager theme(*qApp);
    theme.setMode(faifocode::ThemeManager::Mode::Light);
    auto* dialog = new faifocode::SettingsDialog(faifocode::AppearanceSettings{}, theme);
    auto* section = new TestSettingsPage(QStringLiteral("private/section"));
    auto* watcher = new TestSettingsPage(QStringLiteral("private/watcher"));
    dialog->addPage(section);
    dialog->addPage(watcher);
    auto* workspace = new TestWorkspace(dialog, section);
    QPointer<faifocode::SettingsDialog> alive(dialog);
    int readsWhileClosing = 0;
    connect(workspace, &QObject::destroyed, this, [watcher, &readsWhileClosing, alive] {
        if (alive)
            watcher->probe = &readsWhileClosing;
    });
    // Destroying the scheme panel cancels its preview synchronously. The dialog must
    // stop listening before that can update controls partway through destruction.
    theme.previewMode(faifocode::ThemeManager::Mode::Dark);
    QVERIFY(theme.palette().dark);
    delete workspace;
    QVERIFY(alive.isNull());
    QCOMPARE(readsWhileClosing, 0);
    QVERIFY(!theme.palette().dark);
}

QTEST_MAIN(SettingsDialogTest)
#include "SettingsDialogTest.moc"
