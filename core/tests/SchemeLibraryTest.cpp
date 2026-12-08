#include "app/theme/SchemeLibrary.h"
#include "FaifoAppearance.h"
#include "FaifoBanner.h"
#include "FaifoButton.h"
#include "FaifoChoice.h"
#include "FaifoCommandPalette.h"
#include "FaifoDialog.h"
#include "FaifoSelect.h"
#include "FaifoTextArea.h"
#include "FaifoTextField.h"
#include "FaifoToggle.h"
#include "app/SettingsDialog.h"
#include "app/theme/SchemeLibraryPanel.h"
#include "app/theme/SchemeQuickPicker.h"
#include "ui/BundledFonts.h"
#include "ui/Theme.h"
#include "ui/theme/ThemeSelection.h"
#include <QDir>
#include <QFile>
#include <QLayout>
#include <QLockFile>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUuid>
#include <QWindow>
#include <QtTest>

using namespace faifocode;
namespace {
qsizetype embeddedSchemeCount() {
    QTemporaryDir directory;
    return ColorSchemeCatalog(directory.path()).list().size();
}
} // namespace
class SchemeLibraryTest final : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        registerBundledFonts();
    }
    void recognizesReservedNamespacesAndSourceMetadata();
    void selectionSyncKeepsBuiltinsReadOnly();
    void detectsFormatsAndRoundTrips();
    void importsOnlyChosenVariants();
    void rejectsInvalidInputWithoutWriting();
    void cancelDoesNotImportAndAcceptWritesNewIdentity();
    void searchesBySourceAndProtectsBuiltins();
    void duplicatesAndDeletesAfterConfirmation();
    void persistsSelectionAndResetsRemovedPreferences();
    void lockedSelectionKeepsActiveScheme();
    void appliesSelectedSchemeAndPreferredVariant();
    void previewsImportAndRestoresOnCancel();
    void keyboardPickerPreviewsCommitsAndRestores();
    void appearanceLayoutAndReviewCaptures();
};
void SchemeLibraryTest::recognizesReservedNamespacesAndSourceMetadata() {
    QVERIFY(SchemeLibrary::isBuiltinId(QStringLiteral("builtin-light")));
    QVERIFY(SchemeLibrary::isBuiltinId(QStringLiteral("builtin.future-community-scheme")));
    QVERIFY(!SchemeLibrary::isBuiltinId(QStringLiteral("my-builtin.scheme")));
    QVERIFY(!SchemeLibrary::isBuiltinId(QStringLiteral("builtin")));
    auto scheme = builtinColorScheme(SchemeKind::Dark);
    scheme.id = QStringLiteral("user-copy");
    scheme.metadata = {{QStringLiteral("sourceApp"), QStringLiteral("VS Code")},
                       {QStringLiteral("sourceLabel"), QStringLiteral("Community")}};
    QCOMPARE(SchemeLibrary::sourceLabel(scheme), QStringLiteral("Community"));
    QVERIFY(!SchemeLibrary::isBuiltinId(scheme.id));
    scheme.metadata["sourceLabel"] = QStringLiteral("unrecognized-source");
    QCOMPARE(SchemeLibrary::sourceLabel(scheme), QStringLiteral("VS Code"));
    scheme.metadata = {{QStringLiteral("sourceApp"), QStringLiteral("JetBrains")}};
    QCOMPARE(SchemeLibrary::sourceLabel(scheme), QStringLiteral("JetBrains"));
    scheme.metadata = {};
    QCOMPARE(SchemeLibrary::sourceLabel(scheme), QStringLiteral("FaifoCode"));
    // A scheme saved before the rename still reads as FaifoCode.
    scheme.metadata = {{QStringLiteral("sourceLabel"), QStringLiteral("KetPlus")}};
    QCOMPARE(SchemeLibrary::sourceLabel(scheme), QStringLiteral("FaifoCode"));
}
void SchemeLibraryTest::selectionSyncKeepsBuiltinsReadOnly() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    SchemeLibrary library(root.path());
    QStringList protectedIds;
    for (const auto& scheme : library.catalog().list())
        protectedIds.append(scheme.id);
    // A persisted ID from a newer release must stay read-only even when unavailable.
    protectedIds.append(QStringLiteral("builtin.future-community-scheme"));
    const auto copy =
        library.catalog().duplicate(QStringLiteral("builtin-dark"), QStringLiteral("User copy"));
    QVERIFY(copy.success);
    ThemeManager theme(*qApp, nullptr, root.path());
    SchemeLibraryPanel panel(root.path(), nullptr, &theme);
    panel.resize(900, 700);
    panel.show();
    auto* remove = panel.findChild<faifo::Button*>(QStringLiteral("deleteScheme"));
    QVERIFY(remove);
    for (const auto& id : protectedIds) {
        auto selection = theme.schemeSelection();
        selection.followSystem = false;
        selection.schemeId = copy.scheme.id;
        QVERIFY(theme.setSchemeSelection(selection));
        QTRY_COMPARE(panel.selectedId(), copy.scheme.id);
        QTRY_VERIFY(remove->isEnabled());
        selection.schemeId = id;
        QVERIFY(theme.setSchemeSelection(selection));
        QTRY_COMPARE(panel.selectedId(), id);
        QTRY_VERIFY(!remove->isEnabled());
        // Appearance updates must not re-enable deletion after row rebuilding.
        emit theme.themeChanged();
        QCoreApplication::processEvents();
        QVERIFY2(!remove->isEnabled(), qPrintable(id));
    }
}
void SchemeLibraryTest::detectsFormatsAndRoundTrips() {
    QTemporaryDir root;
    SchemeLibrary library(root.path());
    for (const auto& relative :
         {QStringLiteral("vscode/light.json"), QStringLiteral("jetbrains/dark.icls"),
          QStringLiteral("jetbrains/sample.theme.json")}) {
        const auto batch = SchemeLibrary::inspect(QStringLiteral(SCHEME_FIXTURES "/") + relative);
        QVERIFY2(batch.ok(), qPrintable(SchemeLibrary::diagnosticText(batch.diagnostics)));
        QCOMPARE(batch.candidates.size(), 1);
        const auto added = library.importCandidate(batch.candidates.first());
        QVERIFY(added.success);
        QCOMPARE(SchemeLibrary::sourceLabel(added.scheme), relative.startsWith(u"vscode")
                                                               ? QStringLiteral("VS Code")
                                                               : QStringLiteral("JetBrains"));
    }
    QList<SchemeDiagnostic> diagnostics;
    const auto path = root.filePath(QStringLiteral("export.ketscheme.json"));
    QVERIFY(library.exportScheme(QStringLiteral("builtin-dark"), path, &diagnostics));
    const auto native = SchemeLibrary::inspect(path);
    QVERIFY(native.ok());
    const auto added = library.importCandidate(native.candidates.first());
    QVERIFY(added.success);
    QVERIFY(!added.scheme.id.startsWith(u"builtin-"));
    QCOMPARE(added.scheme.editor, native.candidates.first().scheme.editor);
    QVERIFY(!library.exportScheme(added.scheme.id, root.path(), &diagnostics));
    QVERIFY(!diagnostics.isEmpty());
}
void SchemeLibraryTest::importsOnlyChosenVariants() {
    QTemporaryDir root;
    SchemeLibraryPanel panel(root.path());
    panel.resize(900, 700);
    panel.show();
    panel.inspectFile(QStringLiteral(SCHEME_FIXTURES "/scheme-ui/variants.vsix"));
    faifo::Dialog* variants = nullptr;
    QTRY_VERIFY((variants = panel.findChild<faifo::Dialog*>(QStringLiteral("schemeVariants"))));
    const auto choices = variants->findChildren<faifo::Checkbox*>();
    QCOMPARE(choices.size(), 2);
    choices.last()->setChecked(false);
    for (auto* button : variants->findChildren<faifo::Button*>())
        if (button->text() == QStringLiteral("Review import"))
            QTest::mouseClick(button, Qt::LeftButton);
    faifo::Dialog* report = nullptr;
    QTRY_VERIFY((report = panel.findChild<faifo::Dialog*>(QStringLiteral("schemeImportReport"))));
    const auto text =
        report->findChild<faifo::TextArea*>(QStringLiteral("schemeImportDetails"))->text();
    QVERIFY(text.contains(QStringLiteral("Night variant")));
    QVERIFY(!text.contains(QStringLiteral("Paper variant")));
    QTest::mouseClick(report->findChild<faifo::Button*>(QStringLiteral("acceptSchemeImport")),
                      Qt::LeftButton);
    const auto schemes = ColorSchemeCatalog(root.path()).list();
    QCOMPARE(schemes.size(), embeddedSchemeCount() + 1);
    QCOMPARE(schemes.last().name, QStringLiteral("Night variant"));
}
void SchemeLibraryTest::rejectsInvalidInputWithoutWriting() {
    QTemporaryDir root;
    SchemeLibrary library(root.filePath(QStringLiteral("library")));
    for (const auto& suffix :
         {QStringLiteral("json"), QStringLiteral("icls"), QStringLiteral("vsix"),
          QStringLiteral("jar"), QStringLiteral("txt")}) {
        QFile bad(root.filePath(QStringLiteral("bad.") + suffix));
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("invalid input");
        bad.close();
        const auto batch = SchemeLibrary::inspect(bad.fileName());
        QVERIFY(!batch.ok());
        QVERIFY(!batch.diagnostics.isEmpty());
    }
    QCOMPARE(library.catalog().list().size(), embeddedSchemeCount());
    QVERIFY(!QDir(library.catalog().directory()).exists());
}
void SchemeLibraryTest::cancelDoesNotImportAndAcceptWritesNewIdentity() {
    QTemporaryDir root;
    SchemeLibraryPanel panel(root.path());
    panel.resize(900, 700);
    panel.show();
    const auto path = QStringLiteral(SCHEME_FIXTURES "/vscode/light.json");
    QSignalSpy changed(&panel, &SchemeLibraryPanel::catalogChanged);
    QSignalSpy finished(&panel, &SchemeLibraryPanel::previewFinished);
    panel.inspectFile(path);
    auto* dialog = panel.findChild<faifo::Dialog*>(QStringLiteral("schemeImportReport"));
    QTRY_VERIFY((dialog = panel.findChild<faifo::Dialog*>(QStringLiteral("schemeImportReport"))));
    QVERIFY(dialog->findChild<faifo::TextArea*>(QStringLiteral("schemeImportDetails"))
                ->text()
                .contains("Mapped"));
    QCOMPARE(ColorSchemeCatalog(root.path()).list().size(), embeddedSchemeCount());
    QTest::keyClick(dialog, Qt::Key_Escape);
    QCOMPARE(changed.count(), 0);
    QCOMPARE(finished.count(), 1);
    QCOMPARE(ColorSchemeCatalog(root.path()).list().size(), embeddedSchemeCount());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    panel.inspectFile(path);
    QTRY_VERIFY((dialog = panel.findChild<faifo::Dialog*>(QStringLiteral("schemeImportReport"))));
    auto* accept = dialog->findChild<faifo::Button*>(QStringLiteral("acceptSchemeImport"));
    QVERIFY(accept);
    QTest::mouseClick(accept, Qt::LeftButton);
    QCOMPARE(changed.count(), 1);
    QCOMPARE(ColorSchemeCatalog(root.path()).list().size(), embeddedSchemeCount() + 1);
    QVERIFY(!panel.selectedId().startsWith(u"builtin-"));
}
void SchemeLibraryTest::searchesBySourceAndProtectsBuiltins() {
    QTemporaryDir root;
    SchemeLibrary library(root.path());
    const auto batch =
        SchemeLibrary::inspect(QStringLiteral(SCHEME_FIXTURES "/jetbrains/dark.icls"));
    QVERIFY(batch.ok());
    QVERIFY(library.importCandidate(batch.candidates.first()).success);
    SchemeLibraryPanel panel(root.path());
    panel.resize(900, 700);
    panel.show();
    QVERIFY(!panel.findChild<faifo::Button*>(QStringLiteral("deleteScheme"))->isEnabled());
    auto* search = panel.findChild<faifo::TextField*>(QStringLiteral("schemeSearch"));
    qsizetype matching = 0;
    for (const auto& scheme : library.catalog().list())
        if (SchemeLibrary::sourceLabel(scheme) == u"JetBrains" ||
            scheme.name.contains(QStringLiteral("JetBrains"), Qt::CaseInsensitive))
            ++matching;
    search->setText(QStringLiteral("JetBrains"));
    QCOMPARE(panel.findChildren<faifo::Choice*>().size(), matching);
    search->setText(QStringLiteral("nonexistent-name"));
    QCOMPARE(panel.findChildren<faifo::Choice*>().size(), 0);
    panel.inspectFile(root.filePath(QStringLiteral("missing.json")));
    auto* error = panel.findChild<faifo::Banner*>(QStringLiteral("schemeError"));
    QTRY_COMPARE(error->title(), QStringLiteral("Color scheme error"));
    QVERIFY(!error->isHidden());
}
void SchemeLibraryTest::duplicatesAndDeletesAfterConfirmation() {
    QTemporaryDir root;
    SchemeLibraryPanel panel(root.path());
    panel.resize(900, 700);
    panel.show();
    QTest::mouseClick(panel.findChild<faifo::Button*>(QStringLiteral("duplicateScheme")),
                      Qt::LeftButton);
    auto* dialog = panel.findChild<faifo::Dialog*>(QStringLiteral("duplicateSchemeDialog"));
    QVERIFY(dialog);
    auto* name = dialog->findChild<faifo::TextField*>(QStringLiteral("duplicateSchemeName"));
    name->setText(QStringLiteral("My scheme"));
    for (auto* button : dialog->findChildren<faifo::Button*>())
        if (button->text() == QStringLiteral("Duplicate"))
            QTest::mouseClick(button, Qt::LeftButton);
    QCOMPARE(ColorSchemeCatalog(root.path()).list().size(), embeddedSchemeCount() + 1);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    const auto duplicated = panel.selectedId();
    QSignalSpy removed(&panel, &SchemeLibraryPanel::schemeRemoved);
    QTest::mouseClick(panel.findChild<faifo::Button*>(QStringLiteral("deleteScheme")),
                      Qt::LeftButton);
    auto* confirm = panel.findChild<faifo::Button*>(QStringLiteral("confirmDeleteScheme"));
    QVERIFY(confirm);
    QTest::mouseClick(confirm, Qt::LeftButton);
    QCOMPARE(removed.count(), 1);
    QCOMPARE(removed.first().first().toString(), duplicated);
    QCOMPARE(ColorSchemeCatalog(root.path()).list().size(), embeddedSchemeCount());
    QVERIFY(panel.selectedId().startsWith(u"builtin-"));
}
void SchemeLibraryTest::persistsSelectionAndResetsRemovedPreferences() {
    QTemporaryDir root;
    const auto directory = root.filePath(QStringLiteral("schemes"));
    ColorSchemeCatalog catalog(directory);
    const auto added =
        catalog.duplicate(QStringLiteral("builtin-dark"), QStringLiteral("Custom night"));
    QVERIFY(added.success);
    ThemeManager store(*qApp, nullptr, root.path());
    auto state = store.schemeSelection();
    state.schemeId = added.scheme.id;
    state.darkSchemeId = added.scheme.id;
    state.followSystem = false;
    QVERIFY(store.setSchemeSelection(state));
    SchemeLibraryPanel panel(directory, nullptr, &store);
    panel.resize(900, 900);
    panel.show();
    QCOMPARE(panel.selectedId(), added.scheme.id);
    auto* dark = panel.findChild<faifo::Select*>(QStringLiteral("preferredDarkScheme"));
    QVERIFY(dark);
    QCOMPARE(dark->currentData().toString(), added.scheme.id);
    auto* remove = panel.findChild<faifo::Button*>(QStringLiteral("deleteScheme"));
    QVERIFY(remove->isEnabled());
    QTest::mouseClick(remove, Qt::LeftButton);
    auto* confirm = panel.findChild<faifo::Button*>(QStringLiteral("confirmDeleteScheme"));
    QVERIFY(confirm);
    QTest::mouseClick(confirm, Qt::LeftButton);
    QCOMPARE(store.schemeSelection().schemeId, QStringLiteral("builtin-dark"));
    QCOMPARE(store.schemeSelection().darkSchemeId, QStringLiteral("builtin-dark"));
    QCOMPARE(catalog.list().size(), embeddedSchemeCount());
    QTRY_COMPARE(panel.selectedId(), QStringLiteral("builtin-dark"));
}
void SchemeLibraryTest::lockedSelectionKeepsActiveScheme() {
    QTemporaryDir root;
    ColorSchemeCatalog catalog(root.path());
    const auto added = catalog.duplicate(QStringLiteral("builtin-dark"), QStringLiteral("Keep me"));
    QVERIFY(added.success);
    ThemeManager store(*qApp, nullptr, root.path());
    auto state = store.schemeSelection();
    state.followSystem = false;
    state.schemeId = added.scheme.id;
    QVERIFY(store.setSchemeSelection(state));
    QLockFile lock(root.filePath(QStringLiteral(".selection.lock")));
    QVERIFY(lock.tryLock(0));
    SchemeLibraryPanel panel(root.path(), nullptr, &store);
    panel.resize(900, 900);
    panel.show();
    QTest::mouseClick(panel.findChild<faifo::Button*>(QStringLiteral("deleteScheme")),
                      Qt::LeftButton);
    auto* confirm = panel.findChild<faifo::Button*>(QStringLiteral("confirmDeleteScheme"));
    QVERIFY(confirm);
    QTest::mouseClick(confirm, Qt::LeftButton);
    QCOMPARE(catalog.list().size(), embeddedSchemeCount() + 1);
    QCOMPARE(store.schemeSelection().schemeId, added.scheme.id);
    auto* error = panel.findChild<faifo::Banner*>(QStringLiteral("schemeError"));
    QVERIFY(error->message().contains(QStringLiteral("busy")));
    QVERIFY(!error->isHidden());
}
void SchemeLibraryTest::appliesSelectedSchemeAndPreferredVariant() {
    QTemporaryDir root;
    SchemeLibrary library(root.path());
    const auto batch =
        SchemeLibrary::inspect(QStringLiteral(SCHEME_FIXTURES "/jetbrains/dark.icls"));
    QVERIFY(batch.ok());
    const auto custom = library.importCandidate(batch.candidates.first());
    QVERIFY(custom.success);
    ThemeManager theme(*qApp, nullptr, root.path());
    auto initial = theme.schemeSelection();
    initial.followSystem = false;
    initial.schemeId = QStringLiteral("builtin-light");
    QVERIFY(theme.setSchemeSelection(initial));
    SchemeLibraryPanel panel(root.path(), nullptr, &theme);
    panel.resize(900, 700);
    panel.show();
    faifo::Choice* row = nullptr;
    for (auto* candidate : panel.findChildren<faifo::Choice*>())
        if (candidate->property("schemeId").toString() == custom.scheme.id)
            row = candidate;
    QVERIFY(row);
    QTest::mouseClick(row, Qt::LeftButton);
    QCOMPARE(theme.schemeSelection().schemeId, custom.scheme.id);
    QTRY_COMPARE(theme.colorScheme().id, custom.scheme.id);
    QCOMPARE(theme.colorScheme().editor.value("bg"), QColor("#101820"));
    auto* dark = panel.findChild<faifo::Select*>(QStringLiteral("preferredDarkScheme"));
    QVERIFY(dark);
    const int index = dark->findData(custom.scheme.id);
    QVERIFY(index >= 0);
    dark->setCurrentIndex(index);
    QVERIFY(QMetaObject::invokeMethod(dark, "activated", Q_ARG(int, index)));
    QCOMPARE(theme.schemeSelection().darkSchemeId, custom.scheme.id);
}
void SchemeLibraryTest::previewsImportAndRestoresOnCancel() {
    QTemporaryDir root;
    ThemeManager theme(*qApp, nullptr, root.path());
    auto initial = theme.schemeSelection();
    initial.followSystem = false;
    initial.schemeId = QStringLiteral("builtin-light");
    QVERIFY(theme.setSchemeSelection(initial));
    SchemeLibraryPanel panel(root.path(), nullptr, &theme);
    panel.resize(900, 700);
    panel.show();
    panel.inspectFile(QStringLiteral(SCHEME_FIXTURES "/jetbrains/dark.icls"));
    faifo::Dialog* dialog = nullptr;
    QTRY_VERIFY((dialog = panel.findChild<faifo::Dialog*>(QStringLiteral("schemeImportReport"))));
    auto* preview = dialog->findChild<faifo::Button*>(QStringLiteral("previewImportedScheme"));
    QVERIFY(preview);
    QTest::mouseClick(preview, Qt::LeftButton);
    QTRY_COMPARE(theme.colorScheme().editor.value("bg"), QColor("#101820"));
    QVERIFY(theme.hasSchemePreview());
    QCOMPARE(theme.schemeSelection(), initial);
    QVERIFY(!dialog->isVisible());
    auto* notice = panel.findChild<faifo::Banner*>(QStringLiteral("schemePreviewBanner"));
    QVERIFY(notice && notice->isVisible());
    QCOMPARE(ColorSchemeCatalog(root.path()).list().size(), embeddedSchemeCount());
    QTest::mouseClick(notice->action(), Qt::LeftButton);
    QVERIFY(dialog->isVisible());
    QTest::keyClick(dialog, Qt::Key_Escape);
    QTRY_COMPARE(theme.colorScheme().id, QStringLiteral("builtin-light"));
    QVERIFY(!theme.hasSchemePreview());
    QCOMPARE(theme.schemeSelection(), initial);
    QCOMPARE(ColorSchemeCatalog(root.path()).list().size(), embeddedSchemeCount());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    panel.inspectFile(QStringLiteral(SCHEME_FIXTURES "/jetbrains/dark.icls"));
    QTRY_VERIFY((dialog = panel.findChild<faifo::Dialog*>(QStringLiteral("schemeImportReport"))));
    QTest::mouseClick(dialog->findChild<faifo::Button*>(QStringLiteral("previewImportedScheme")),
                      Qt::LeftButton);
    QTRY_VERIFY(theme.hasSchemePreview());
    notice = panel.findChild<faifo::Banner*>(QStringLiteral("schemePreviewBanner"));
    QVERIFY(notice && notice->isVisible());
    QTest::keyClick(notice->action(), Qt::Key_Escape);
    QTRY_VERIFY(!theme.hasSchemePreview());
    QTRY_COMPARE(theme.colorScheme().id, QStringLiteral("builtin-light"));
    QCOMPARE(ColorSchemeCatalog(root.path()).list().size(), embeddedSchemeCount());
}
void SchemeLibraryTest::keyboardPickerPreviewsCommitsAndRestores() {
    QTemporaryDir root;
    ThemeManager theme(*qApp, nullptr, root.path());
    auto initial = theme.schemeSelection();
    initial.followSystem = false;
    initial.schemeId = QStringLiteral("builtin-light");
    QVERIFY(theme.setSchemeSelection(initial));
    QWidget window;
    window.resize(900, 700);
    window.show();
    QPointer<SchemeQuickPicker> picker = new SchemeQuickPicker(theme, &window, root.path());
    picker->open();
    // The palette opens in its own popup window over the main window, so native child windows
    // such as Pro's transcript view cannot paint over it.
    QWidget* host = picker->palette()->window();
    QVERIFY(host != &window);
    QVERIFY(host->windowFlags().testFlag(Qt::Popup));
    QTRY_VERIFY(host->isVisible());
    QCOMPARE(host->geometry(), QRect(window.mapToGlobal(QPoint(0, 0)), window.size()));
    QTest::keyClick(picker->palette()->searchField(), Qt::Key_Down);
    QTRY_COMPARE(theme.colorScheme().id, QStringLiteral("builtin-dark"));
    QCOMPARE(theme.schemeSelection(), initial);
    QTest::keyClick(picker->palette()->searchField(), Qt::Key_Escape);
    QTRY_VERIFY(picker.isNull());
    QTRY_COMPARE(theme.colorScheme().id, QStringLiteral("builtin-light"));
    QCOMPARE(theme.schemeSelection(), initial);
    picker = new SchemeQuickPicker(theme, &window, root.path());
    picker->open();
    QTest::keyClick(picker->palette()->searchField(), Qt::Key_Down);
    QTest::keyClick(picker->palette()->searchField(), Qt::Key_Return);
    QTRY_VERIFY(picker.isNull());
    QCOMPARE(theme.schemeSelection().schemeId, QStringLiteral("builtin-dark"));
    QTRY_COMPARE(theme.colorScheme().id, QStringLiteral("builtin-dark"));
    QVERIFY(!theme.hasSchemePreview());
    QVERIFY(theme.setSchemeSelection(initial));
    picker = new SchemeQuickPicker(theme, &window, root.path());
    picker->open();
    QTest::keyClick(picker->palette()->searchField(), Qt::Key_Down);
    QVERIFY(theme.hasSchemePreview());
    ThemeSelectionStore otherProcess(root.path());
    auto external = otherProcess.selection();
    external.followSystem = false;
    external.schemeId = QStringLiteral("builtin-dark");
    QVERIFY(otherProcess.commit(external));
    QTRY_VERIFY(picker.isNull());
    QCOMPARE(theme.schemeSelection(), external);
    QVERIFY(!theme.hasSchemePreview());
}
void SchemeLibraryTest::appearanceLayoutAndReviewCaptures() {
    const bool native = qEnvironmentVariableIsSet("FAIFOCODE_SCHEME_CAPTURE_NATIVE");
    QScreen* captureScreen = nullptr;
    if (native) {
        for (auto* screen : qApp->screens())
            if ((screen->name() + screen->manufacturer() + screen->model())
                    .contains("DELL", Qt::CaseInsensitive))
                captureScreen = screen;
        QVERIFY2(captureScreen,
                 "Native review requires the secondary DELL display; no window was opened");
        QVERIFY2(captureScreen != qApp->primaryScreen(),
                 "The DELL capture display must be secondary");
        qInfo() << "Native scheme review screen:" << captureScreen->name()
                << captureScreen->geometry();
    }
    const auto output = qEnvironmentVariable("FAIFOCODE_SCHEME_CAPTURE_DIR");
    if (!output.isEmpty())
        QVERIFY(QDir().mkpath(output));
    const auto previousName = qApp->applicationName();
    qApp->setApplicationName(QStringLiteral("scheme-review-") +
                             QUuid::createUuid().toString(QUuid::WithoutBraces));
    const auto profile = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const auto cleanup = qScopeGuard([profile, previousName] {
        qApp->setApplicationName(previousName);
        QDir(profile).removeRecursively();
    });
    {
        SchemeLibrary library;
        for (const auto& fixture :
             {QStringLiteral("vscode/light.json"), QStringLiteral("jetbrains/dark.icls")}) {
            const auto batch =
                SchemeLibrary::inspect(QStringLiteral(SCHEME_FIXTURES "/") + fixture);
            QVERIFY(batch.ok());
            QVERIFY(library.importCandidate(batch.candidates.first()).success);
        }
        ThemeManager theme(*qApp);
        SettingsDialog dialog(AppearanceSettings::defaults(), theme);
        dialog.resize(1100, 900);
        if (native) {
            dialog.setScreen(captureScreen);
            dialog.move(captureScreen->availableGeometry().topLeft() + QPoint(32, 32));
        }
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        if (native)
            QCOMPARE(dialog.windowHandle()->screen(), captureScreen);
        auto* panel = dialog.findChild<SchemeLibraryPanel*>();
        QVERIFY(panel);
        auto preferred = theme.schemeSelection();
        for (const auto& scheme : library.catalog().list())
            if (!SchemeLibrary::isBuiltinId(scheme.id) && scheme.kind == SchemeKind::Dark)
                preferred.darkSchemeId = scheme.id;
        QVERIFY(theme.setSchemeSelection(preferred));
        auto* reset = dialog.findChild<faifo::Button*>(QStringLiteral("settingsResetButton"));
        QVERIFY(reset);
        QTest::mouseClick(reset, Qt::LeftButton);
        QCOMPARE(theme.schemeSelection(), ThemeSelection{});
        auto* scroll = dialog.findChild<QScrollArea*>(QStringLiteral("appearanceSettingsScroll"));
        QVERIFY(scroll);
        for (auto mode : {ThemeManager::Mode::Light, ThemeManager::Mode::Dark}) {
            theme.setMode(mode);
            for (int zoom : {90, 100, 110, 125}) {
                theme.setInterfaceScale(14, zoom);
                for (const auto& size : {QSize(760, 650), QSize(1100, 900)}) {
                    dialog.resize(size);
                    QCoreApplication::processEvents();
                    if (scroll->horizontalScrollBar()->maximum() != 0) {
                        qInfo() << "Layout cell" << int(mode) << zoom << size << "content minimum"
                                << scroll->widget()->minimumSizeHint() << "library minimum"
                                << panel->minimumSizeHint();
                        const auto* cardLayout = panel->parentWidget()->layout();
                        for (int i = 0; i < cardLayout->count(); ++i)
                            qInfo() << "Theme section" << i << cardLayout->itemAt(i)->minimumSize();
                    }
                    QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
                    auto* search =
                        panel->findChild<faifo::TextField*>(QStringLiteral("schemeSearch"));
                    auto* import = panel->findChild<faifo::Button*>(QStringLiteral("importScheme"));
                    QVERIFY(search && import);
                    QVERIFY(!search->geometry().intersects(import->geometry()));
                }
            }
            theme.setInterfaceScale(14, 100);
            QCoreApplication::processEvents();
            QTRY_VERIFY(panel->findChild<faifo::Select*>(QStringLiteral("preferredLightScheme"))
                            ->isVisibleTo(&dialog));
            QTRY_VERIFY(panel->findChild<faifo::Select*>(QStringLiteral("preferredDarkScheme"))
                            ->isVisibleTo(&dialog));
            if (!output.isEmpty())
                QVERIFY(dialog.grab().save(QDir(output).filePath(
                    mode == ThemeManager::Mode::Light ? QStringLiteral("appearance-light.png")
                                                      : QStringLiteral("appearance-dark.png"))));
        }
        panel->inspectFile(QStringLiteral(SCHEME_FIXTURES "/jetbrains/dark.icls"));
        faifo::Dialog* report = nullptr;
        QTRY_VERIFY(
            (report = dialog.findChild<faifo::Dialog*>(QStringLiteral("schemeImportReport"))));
        QVERIFY(report->isVisible());
        QCoreApplication::processEvents();
        if (!output.isEmpty())
            QVERIFY(dialog.grab().save(QDir(output).filePath(QStringLiteral("import-report.png"))));
        QTest::keyClick(report, Qt::Key_Escape);
        QCOMPARE(library.catalog().list().size(), embeddedSchemeCount() + 2);
        dialog.close();
    }
}
QTEST_MAIN(SchemeLibraryTest)
#include "SchemeLibraryTest.moc"
