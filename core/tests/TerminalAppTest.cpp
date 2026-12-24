#include "terminal_app/SecureKeyboardEntry.h"
#include "terminal_app/TerminalAppearance.h"
#include "terminal_app/TerminalWindow.h"

#include "terminal/TerminalProfileStore.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalTab.h"
#include "terminal/TerminalView.h"
#include "ui/BundledFonts.h"
#include "ui/theme/ThemeSchemeController.h"

#include "FaifoAppearance.h"
#include "FaifoDialog.h"
#include "FaifoProfile.h"
#include "FaifoStyle.h"
#include "FaifoTokens.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QFontInfo>
#include <QHash>
#include <QInputMethodEvent>
#include <QInputMethodQueryEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include <algorithm>

namespace faifocode {

class TerminalAppTest final : public QObject {
    Q_OBJECT

  public slots:
    void recordOpen(const QUrl& url) { opened_.append(url); }

  private slots:
    void initTestCase();
    void cleanup();
    void createsAndClosesTabs();
    void opensLinkedFilesInTheDefaultApplication();
    void newTabsInheritAnUnsavedSchemePreview();
    void editMenuOpensThePasteSettings();
    void drawsTheTabStripActions();
    void followsTheKitAppearance();
    void savesAndRestoresTheAppearance();
    void usesTheSavedFontFamily();
    void interfaceZoomPersistsWithoutChangingTerminalText();
    void showsTheFaifoTermName();
    void aboutUsesTheKitDialog();
    void markMenusHaveKeysOfTheirOwn();
    void namesABookmark();
    void drawsTheTerminalInPortoFaifoMono();
    void composingTextCoversTheCellsUnderIt();
    void inputMethodsRewriteTheWordBeingTyped_data();
    void inputMethodsRewriteTheWordBeingTyped();

  private:
    QList<QUrl> opened_;
};

void TerminalAppTest::initTestCase() {
    // Keep the developer's own FaifoTerm preferences out of the test.
    QCoreApplication::setOrganizationName(QStringLiteral("FaifoTermAppTest"));
    QCoreApplication::setApplicationName(QStringLiteral("TerminalAppTest"));
    QSettings().clear();
    // The app's own setup (main.cpp), so the window is tested under the profile and style it
    // ships with.
    faifo::Profile::setCurrent(faifo::Profile::ketPlus());
    faifo::Style::install(*qApp);
}

void TerminalAppTest::cleanup() {
    QSettings().clear();
    TerminalProfileStore::shared().reload();
    faifo::Appearance::instance().setZoom(1);
    faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
}

void TerminalAppTest::opensLinkedFilesInTheDefaultApplication() {
    QTemporaryDir directory;
    const QString text = directory.filePath(QStringLiteral("notes.txt"));
    const QString program = directory.filePath(QStringLiteral("tool.jar"));
    for (const QString& path : {text, program}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(QByteArray::fromHex("504b0304000000")) > 0);
    }
    QDesktopServices::setUrlHandler(QStringLiteral("file"), this, "recordOpen");
    const auto restore =
        qScopeGuard([] { QDesktopServices::unsetUrlHandler(QStringLiteral("file")); });
    TerminalWindow window(directory.path());
    auto* view = window.findChild<TerminalView*>();
    QVERIFY(view != nullptr);
    emit view->fileLinkActivated(program, 0, 0);
    QVERIFY(opened_.isEmpty());
    emit view->fileLinkActivated(text, 12, 5);
    QCOMPARE(opened_, QList<QUrl>{QUrl::fromLocalFile(text)});
}

void TerminalAppTest::createsAndClosesTabs() {
    TerminalWindow window(QDir::tempPath());
    auto* tabs = window.findChild<QTabWidget*>();
    QVERIFY(tabs != nullptr);
    QCOMPARE(tabs->count(), 1);

    QAction* newTabAction = nullptr;
    QAction* closeTabAction = nullptr;
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action->objectName() == QStringLiteral("newTabAction")) {
            newTabAction = action;
        } else if (action->text() == QStringLiteral("Close Tab")) {
            closeTabAction = action;
        }
    }
    QVERIFY(newTabAction != nullptr);
    QVERIFY(closeTabAction != nullptr);

    newTabAction->trigger();
    QCOMPARE(tabs->count(), 2);
    QCOMPARE(tabs->currentIndex(), 1);

    closeTabAction->trigger();
    QCOMPARE(tabs->count(), 1);
    QCOMPARE(tabs->currentIndex(), 0);
}

void TerminalAppTest::editMenuOpensThePasteSettings() {
    TerminalWindow window(QDir::tempPath());
    window.show();
    const auto actions = window.findChildren<QAction*>();
    const auto found = std::find_if(actions.begin(), actions.end(), [](const QAction* action) {
        return action->text() == QStringLiteral("Paste Settings…");
    });
    QVERIFY(found != actions.end());

    (*found)->trigger();
    auto* dialog = window.findChild<faifo::Dialog*>(QStringLiteral("pasteSettings"));
    QVERIFY(dialog != nullptr);
    QVERIFY(dialog->findChild<QWidget*>(QStringLiteral("askBeforeRiskyPaste")) != nullptr);
    QVERIFY(dialog->findChild<QWidget*>(QStringLiteral("pasteLineLimit")) != nullptr);
    dialog->accept();
}

void TerminalAppTest::drawsTheTabStripActions() {
    TerminalWindow window(QDir::tempPath());
    auto* actions = window.findChild<QWidget*>(QStringLiteral("terminalTabActions"));
    QVERIFY(actions != nullptr);
    QStringList labels;
    for (const QAbstractButton* button : actions->findChildren<QAbstractButton*>()) {
        // Show All Panes appears only while a pane is zoomed.
        if (!button->isHidden())
            labels.append(button->toolTip());
    }
    QCOMPARE(labels, QStringList({QStringLiteral("New tab"), QStringLiteral("Find in terminal"),
                                  QStringLiteral("Clear terminal scrollback"),
                                  QStringLiteral("Restart terminal session")}));

    auto* tabs = window.findChild<QTabWidget*>();
    actions->findChildren<QAbstractButton*>().constFirst()->click();
    QCOMPARE(tabs->count(), 2);
}

void TerminalAppTest::followsTheKitAppearance() {
    // The grid is drawn on page-bg and recolours when the kit appearance changes.
    faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Light);
    TerminalWindow window(QDir::tempPath());
    window.resize(640, 400);
    window.show();
    TerminalView* view = window.currentTab()->view();
    const auto background = [view] {
        const QImage image = view->viewport()->grab().toImage();
        return QColor(image.pixel(image.width() - 4, image.height() - 4));
    };
    QTRY_COMPARE(background(), faifo::Tokens::color(u"page-bg", faifo::Theme::Light));

    faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Dark);
    QTRY_COMPARE(background(), faifo::Tokens::color(u"page-bg", faifo::Theme::Dark));
}

void TerminalAppTest::newTabsInheritAnUnsavedSchemePreview() {
    TerminalWindow window(QDir::tempPath());
    window.show();
    auto* original = window.currentTab();
    auto* controller = qApp->findChild<ThemeSchemeController*>(QStringLiteral("terminalSchemes"));
    QVERIFY(controller);
    auto scheme = builtinColorScheme(SchemeKind::Light);
    scheme.id = QStringLiteral("unsaved-terminal");
    scheme.terminal[QStringLiteral("bg")] = QColor(12, 34, 56);
    controller->preview(scheme);
    const auto restore = qScopeGuard([&] { controller->cancelPreview(); });
    QTRY_COMPARE(controller->scheme().id, QStringLiteral("unsaved-terminal"));
    const auto background = [](TerminalTab* tab) {
        const auto image = tab->view()->viewport()->grab().toImage();
        return image.pixelColor(image.width() - 4, image.height() - 4);
    };
    QTRY_COMPARE(background(original), QColor(12, 34, 56));
    QCOMPARE(window.currentTab(), original);
    window.addTab(QDir::tempPath());
    QVERIFY(window.currentTab() != original);
    QTRY_COMPARE(background(window.currentTab()), QColor(12, 34, 56));
}

void TerminalAppTest::savesAndRestoresTheAppearance() {
    {
        TerminalWindow window(QDir::tempPath());
        QAction* dark = nullptr;
        for (QAction* action : window.findChildren<QAction*>()) {
            if (action->text() == QStringLiteral("Dark")) {
                dark = action;
            }
        }
        QVERIFY(dark != nullptr);
        dark->trigger();
    }
    QCOMPARE(QSettings().value(QStringLiteral("appearance/theme")).toString(),
             QStringLiteral("dark"));
    QCOMPARE(faifo::Appearance::instance().mode(), faifo::Appearance::Mode::Dark);

    // A value ThemeManager saved before the move to the kit still applies.
    faifo::Appearance::instance().setMode(faifo::Appearance::Mode::Dark);
    QSettings().setValue(QStringLiteral("appearance/theme"), QStringLiteral("light"));
    restoreTerminalAppearance();
    QCOMPARE(faifo::Appearance::instance().mode(), faifo::Appearance::Mode::Light);

    QSettings().setValue(QStringLiteral("appearance/theme"), QStringLiteral("sepia"));
    restoreTerminalAppearance();
    QCOMPARE(faifo::Appearance::instance().mode(), faifo::Appearance::Mode::Light);
}

void TerminalAppTest::interfaceZoomPersistsWithoutChangingTerminalText() {
    TerminalWindow window(QDir::tempPath());
    auto* zoom = window.findChild<QAction*>(QStringLiteral("terminalInterfaceZoom125"));
    QVERIFY(zoom);
    const int textSize = window.currentTab()->view()->font().pixelSize();
    zoom->trigger();
    QCOMPARE(faifo::Appearance::instance().zoom(), 1.25);
    QCOMPARE(window.currentTab()->view()->font().pixelSize(), textSize);
    faifo::Appearance::instance().setZoom(1);
    restoreTerminalAppearance();
    QCOMPARE(faifo::Appearance::instance().zoom(), 1.25);
    QVERIFY(zoom->isChecked());
}

void TerminalAppTest::usesTheSavedFontFamily() {
    QString family;
    const QString fixedFamily =
        QFontInfo(QFontDatabase::systemFont(QFontDatabase::FixedFont)).family();
    for (const QString& candidate : QFontDatabase::families()) {
        if (QFontDatabase::isFixedPitch(candidate) && candidate != fixedFamily &&
            QFontInfo(QFont(candidate)).family() == candidate) {
            family = candidate;
            break;
        }
    }
    if (family.isEmpty()) {
        QSKIP("No second fixed-pitch family is installed");
    }
    QSettings().setValue(QStringLiteral("terminal/fontFamily"), QStringLiteral(" %1 ").arg(family));
    TerminalProfileStore::shared().reload(); // As at the app's next start.
    TerminalWindow window(QDir::tempPath());
    QCOMPARE(QFontInfo(window.currentTab()->view()->font()).family(), family);
}

void TerminalAppTest::showsTheFaifoTermName() {
    // ADR 0029: users see FaifoTerm; the application name keeps naming the settings.
    TerminalWindow window(QDir::tempPath());
    QVERIFY2(window.windowTitle().endsWith(QStringLiteral(" — FaifoTerm")),
             qPrintable(window.windowTitle()));
    QStringList texts;
    for (const QAction* action : window.findChildren<QAction*>()) {
        texts.append(action->text());
    }
    QVERIFY(texts.contains(QStringLiteral("Quit FaifoTerm")));
    QVERIFY(texts.contains(QStringLiteral("About FaifoTerm")));
}

void TerminalAppTest::aboutUsesTheKitDialog() {
    TerminalWindow window(QDir::tempPath());
    window.show();
    QAction* about = nullptr;
    for (auto* action : window.findChildren<QAction*>()) {
        if (action->text() == QStringLiteral("About FaifoTerm"))
            about = action;
    }
    QVERIFY(about != nullptr);
    QString title;
    QString body;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = window.findChild<faifo::Dialog*>();
        if (dialog == nullptr)
            return;
        title = dialog->title();
        if (auto* label = qobject_cast<QLabel*>(dialog->body()))
            body = label->text();
        QTest::keyClick(dialog, Qt::Key_Escape);
    });
    about->trigger();
    QCOMPARE(title, QStringLiteral("About FaifoTerm"));
    QVERIFY2(body.contains(QStringLiteral("Porto Faifo Symbols")), qPrintable(body));
}

void TerminalAppTest::markMenusHaveKeysOfTheirOwn() {
    TerminalWindow window(QDir::tempPath());
    for (const char* name : {"terminalMarksMenu", "terminalBookmarksMenu"})
        QVERIFY(window.findChild<QMenu*>(QLatin1StringView(name)) != nullptr);
    QHash<QKeySequence, QString> owners;
    for (const QAction* action : window.findChildren<QAction*>()) {
        for (const QKeySequence& keys : action->shortcuts()) {
            QVERIFY2(!owners.contains(keys),
                     qPrintable(QStringLiteral("%1: %2 and %3")
                                    .arg(keys.toString(), owners.value(keys), action->text())));
            owners.insert(keys, action->text());
        }
    }
    QCOMPARE(owners.value(QKeySequence(QStringLiteral("Ctrl+U"))), QStringLiteral("Mark"));
}

void TerminalAppTest::namesABookmark() {
    TerminalWindow window(QDir::tempPath());
    window.show();
    // The dialog submits through a shortcut, which only an active window gets.
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    TerminalView* view = window.currentTab()->view();
    bool submitted = false;
    QTimer::singleShot(0, &window, [&window, &submitted] {
        auto* dialog = window.findChild<faifo::Dialog*>(QStringLiteral("textDialog"));
        auto* field = window.findChild<QLineEdit*>(QStringLiteral("textField"));
        if (dialog == nullptr || field == nullptr)
            return;
        QTest::keyClicks(field, "Green run");
        QTest::keyClick(field, Qt::Key_Return);
        submitted = !dialog->isOpen();
        // A dialog that ignored Return would wait forever; Escape ends the case.
        if (!submitted)
            QTest::keyClick(dialog, Qt::Key_Escape);
    });
    view->insertNamedBookmark();
    QVERIFY(submitted);
    QCOMPARE(view->bookmarks().size(), 1);
    QCOMPARE(view->bookmarks().constFirst().name, QStringLiteral("Green run"));
}

void TerminalAppTest::drawsTheTerminalInPortoFaifoMono() {
    // The app registers the embedded Porto Faifo fonts at startup (main.cpp); with no saved
    // family the terminal uses the profile's monospace, which is Porto Faifo Mono once installed.
    const QStringList families = registerBundledFonts();
    QVERIFY2(families.contains(QStringLiteral("Porto Faifo Sans")),
             qPrintable(families.join(u',')));
    QVERIFY2(families.contains(QStringLiteral("Porto Faifo Mono")),
             qPrintable(families.join(u',')));
    TerminalWindow window(QDir::tempPath());
    QCOMPARE(QFontInfo(window.currentTab()->view()->font()).family(),
             QStringLiteral("Porto Faifo Mono"));
}

void TerminalAppTest::composingTextCoversTheCellsUnderIt() {
    // An IME keeps the word being typed as preedit text while zsh-autosuggestions draws its
    // dimmed suggestion under the cursor. The preedit must hide that suggestion rather than be
    // painted on top of it, so the result matches composing over empty cells.
    const auto render = [](const QByteArray& shellOutput) {
        TerminalSession session;
        TerminalView view(session);
        view.setFocusPolicy(Qt::NoFocus);
        view.resize(320, 120);
        view.show();
        session.feedOutput(shellOutput);
        QInputMethodEvent compose(QStringLiteral("a"), {});
        QCoreApplication::sendEvent(&view, &compose);
        QCoreApplication::processEvents();
        return view.viewport()->grab().toImage();
    };
    const QImage overSuggestion = render(QByteArrayLiteral("\x1b[90mW\x1b[0m\r"));
    const QImage overBlank = render(QByteArrayLiteral("\r"));
    QCOMPARE(overSuggestion.size(), overBlank.size());
    QVERIFY(overSuggestion == overBlank);
}

void TerminalAppTest::inputMethodsRewriteTheWordBeingTyped_data() {
    QTest::addColumn<bool>("secure");
    QTest::newRow("plain") << false;
    // The calls are fakes: this covers the terminal's side of the contract while Secure
    // Keyboard Entry is held, not what macOS or a real input method does in secure input.
    QTest::newRow("secure keyboard entry") << true;
}

void TerminalAppTest::inputMethodsRewriteTheWordBeingTyped() {
    // VNInput types each letter straight into the shell (so zsh completion sees it) and later
    // rewrites the word, for example "duy" -> "dụy". The terminal reports what was typed as the
    // text before the cursor and turns a replacement into backspaces plus the new text.
    QFETCH(bool, secure);
    int held = 0;
    SecureKeyboardEntry entry({[&held] { return ++held > 0; }, [&held] { return --held >= 0; }});
    entry.setOn(secure);
    TerminalWindow window(QDir::tempPath(), {}, {}, &entry);
    window.show();
    entry.setTerminalActive(true);
    QCOMPARE(held, secure ? 1 : 0);
    // Not the tab's own session, whose shell would answer on its own time.
    TerminalSession session;
    TerminalView view(session, &window);
    QByteArray sent;
    QObject::connect(&session, &TerminalSession::inputGenerated,
                     [&sent](const QByteArray& bytes) { sent += bytes; });
    const auto commit = [&view](const QString& text, int from = 0, int length = 0) {
        QInputMethodEvent event;
        event.setCommitString(text, from, length);
        QCoreApplication::sendEvent(&view, &event);
    };
    const auto query = [&view](Qt::InputMethodQuery property) {
        QInputMethodQueryEvent event(property);
        QCoreApplication::sendEvent(&view, &event);
        return event.value(property);
    };

    commit(QStringLiteral("d"));
    commit(QStringLiteral("u"));
    commit(QStringLiteral("y"));
    QCOMPARE(query(Qt::ImSurroundingText).toString(), QStringLiteral("duy"));
    QCOMPARE(query(Qt::ImCursorPosition).toInt(), 3);
    QCOMPARE(sent, QByteArrayLiteral("duy"));

    sent.clear();
    commit(QString::fromUtf8("dụy"), -3, 3);
    QCOMPARE(sent, QByteArray("\x7f\x7f\x7f") + QString::fromUtf8("dụy").toUtf8());
    QCOMPARE(query(Qt::ImSurroundingText).toString(), QString::fromUtf8("dụy"));

    // Replacing only the middle keeps the tail, which is typed again after it.
    sent.clear();
    commit(QStringLiteral("u"), -2, 1);
    QCOMPARE(sent, QByteArrayLiteral("\x7f\x7fuy"));
    QCOMPARE(query(Qt::ImSurroundingText).toString(), QStringLiteral("duy"));

    // A key that moves the shell cursor ends the word: nothing before it can be rewritten.
    QTest::keyClick(&view, Qt::Key_Left);
    QCOMPARE(query(Qt::ImSurroundingText).toString(), QString());
    sent.clear();
    commit(QStringLiteral("x"), -3, 3);
    QCOMPARE(sent, QByteArrayLiteral("x"));
}

} // namespace faifocode

QTEST_MAIN(faifocode::TerminalAppTest)

#include "TerminalAppTest.moc"
