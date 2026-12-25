#include "terminal/PasteGuard.h"
#include "terminal/PasteQuestion.h"
#include "terminal/PasteSettingsForm.h"
#include "terminal/TerminalSession.h"
#include "terminal/TerminalView.h"

#include "FaifoDialog.h"
#include "FaifoTextArea.h"

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QLabel>
#include <QSettings>
#include <QSignalSpy>
#include <QtTest>

#include <optional>
#include <utility>

namespace faifocode {

class PasteGuardTest final : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void reviewsText_data();
    void reviewsText();
    void removesControlCharacters();
    void joinsLines_data();
    void joinsLines();
    void previewShowsControlCharacters();
    void countsHiddenCharacters_data();
    void countsHiddenCharacters();
    void previewShowsHiddenCharacters();
    void questionNamesWhatThePreviewLeavesOut();
    void settingsKeepBounds();
    void sessionFollowsBracketedPaste();
    void sessionNeverSendsAnEarlyPasteEnd();
    void viewAsksBeforeRiskyPaste_data();
    void viewAsksBeforeRiskyPaste();
    void viewPastesTheChosenForm();
    void viewPastesWindowsLineBreaks();
    void viewAsksAgainWhenLinesWouldNowRun();
    void questionClosesWithItsView();
    void questionOffersThreeChoices();
    void questionStartsOnCancel();
    void questionDisablesOneLineForOneLine();
    void formSavesEachChange();
};

void PasteGuardTest::initTestCase() {
    // Keep the developer's own preferences out of the test.
    QCoreApplication::setOrganizationName(QStringLiteral("FaifoCodePasteGuardTest"));
    QCoreApplication::setApplicationName(QStringLiteral("PasteGuardTest"));
}

void PasteGuardTest::init() { QSettings().clear(); }

void PasteGuardTest::reviewsText_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<bool>("bracketed");
    QTest::addColumn<int>("lines");
    QTest::addColumn<bool>("risky");
    const QString long3 = QStringLiteral("a\nb\nc\n");
    QTest::newRow("empty") << QString() << false << 0 << false;
    QTest::newRow("one line") << QStringLiteral("ls -la") << false << 1 << false;
    QTest::newRow("tab") << QStringLiteral("a\tb") << false << 1 << false;
    QTest::newRow("vietnamese") << QStringLiteral("Tiếng Việt 🙂") << false << 1 << false;
    QTest::newRow("break, not bracketed") << QStringLiteral("ls\n") << false << 1 << true;
    QTest::newRow("break, bracketed") << QStringLiteral("ls\n") << true << 1 << false;
    QTest::newRow("return, not bracketed") << QStringLiteral("a\rb") << false << 2 << true;
    QTest::newRow("CRLF counts once") << QStringLiteral("a\r\nb\r\n") << true << 2 << false;
    QTest::newRow("at the limit") << QStringLiteral("a\nb\n") << true << 2 << false;
    QTest::newRow("over the limit") << long3 << true << 3 << true;
    QTest::newRow("escape, bracketed") << QStringLiteral("a\x1b[201~b") << true << 1 << true;
    QTest::newRow("C1, bracketed") << (QStringLiteral("a") + QChar(0x9b)) << true << 1 << true;
    QTest::newRow("Ctrl+C, bracketed") << QStringLiteral("a\x03") << true << 1 << true;
}

void PasteGuardTest::reviewsText() {
    QFETCH(QString, text);
    QFETCH(bool, bracketed);
    const PasteReview review = paste_guard::review(text, bracketed, 2);
    QTEST(review.lines, "lines");
    QTEST(review.risky(), "risky");
}

void PasteGuardTest::removesControlCharacters() {
    QString text = QStringLiteral("a\tb\r\nc\n");
    for (char16_t code = 0; code < 0x20; ++code)
        if (code != '\t' && code != '\r' && code != '\n')
            text.append(QChar(code));
    for (char16_t code = 0x7f; code < 0xa0; ++code)
        text.append(QChar(code));
    QCOMPARE(paste_guard::withoutControlCharacters(text + QStringLiteral("ế🙂")),
             QStringLiteral("a\tb\r\nc\nế🙂"));
}

void PasteGuardTest::joinsLines_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<QString>("joined");
    QTest::newRow("lines") << QStringLiteral("a\r\n  b\n\nc\n") << QStringLiteral("a b c");
    QTest::newRow("continuation") << QStringLiteral("curl \\\n  -s \\\n  url\n")
                                  << QStringLiteral("curl -s url");
    QTest::newRow("path") << QStringLiteral("C:\\dir\\\nb") << QStringLiteral("C:\\dir\\ b");
    QTest::newRow("only breaks") << QStringLiteral("\n\n") << QString();
}

void PasteGuardTest::joinsLines() {
    QFETCH(QString, text);
    QTEST(paste_guard::asOneLine(text), "joined");
}

void PasteGuardTest::previewShowsControlCharacters() {
    QCOMPARE(paste_guard::preview(QStringLiteral("a\x1b[201~\x7f\r\nb")),
             QStringLiteral("a\u241b[201~\u2421\nb"));
    QCOMPARE(paste_guard::preview(QStringLiteral("a\nb\n")), QStringLiteral("a\nb"));
    QVERIFY(paste_guard::preview(QString(1000000, QLatin1Char('a'))).size() < 30000);
}

void PasteGuardTest::countsHiddenCharacters_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<int>("hidden");
    const auto row = [](const char* name, const char32_t* text, const int hidden) {
        QTest::newRow(name) << QString::fromUcs4(text) << hidden;
    };
    row("override", U"echo a\u202eb", 1);
    row("isolates and marks", U"\u2066a\u2069\u200e\u200f\u061c", 5);
    row("zero width space", U"rm\u200b -rf", 1);
    row("word joiner, BOM, soft hyphen", U"x\ufeffa\u2060b\u00adc", 3);
    // fromUcs4 reads a mark at the start as the byte order and drops it; a clipboard can hold one.
    QTest::newRow("BOM at the start") << QChar(0xfeff) + QStringLiteral("ls") << 1;
    row("line separators", U"a\u2028b\u2029", 2);
    row("joiner between Latin letters", U"pay\u200dpal\u200c.com", 2);
    row("joiner alone", U"\u200d", 1);
    row("two joiners", U"\u0645\u06cc\u200c\u200c\u062e", 1);
    row("tag text", U"ls\U000e0072\U000e006d", 2);
    row("tags after a black flag", U"\U0001f3f4\U000e0072\U000e006d", 2);
    row("too many tags for a flag",
        U"\U0001f3f4\U000e0061\U000e0061\U000e0061\U000e0061\U000e0061\U000e0061\U000e0061"
        U"\U000e007f",
        8);
    row("Persian", U"\u0645\u06cc\u200c\u062e\u0648\u0627\u0647\u0645", 0);
    row("Arabic after a vowel sign", U"\u0628\u064e\u200c\u0627", 0);
    row("Arabic number sign", U"\u0600\u0661", 0);
    row("Hindi half form", U"\u0915\u094d\u200d\u0937", 0);
    row("Bengali", U"\u09b0\u200d\u09cd\u09af", 0);
    row("Sinhala", U"\u0dc1\u0dca\u200d\u0dbb\u0dd3", 0);
    row("Malayalam at the end of a word", U"\u0d28\u0d4d\u200d done", 0);
    row("family", U"\U0001f468\u200d\U0001f469\u200d\U0001f467", 0);
    row("skin tone", U"\U0001f9d1\U0001f3fd\u200d\U0001f4bb", 0);
    row("after a variation selector", U"\U0001f3f3\ufe0f\u200d\U0001f308", 0);
    row("flag of Scotland",
        U"\U0001f3f4\U000e0067\U000e0062\U000e0073\U000e0063\U000e0074\U000e007f", 0);
    row("Vietnamese", U"Ti\u1ebfng Vi\u1ec7t e\u0301", 0);
}

void PasteGuardTest::countsHiddenCharacters() {
    QFETCH(QString, text);
    QFETCH(int, hidden);
    const PasteReview review = paste_guard::review(text, true, 100);
    QCOMPARE(review.hiddenCharacters, hidden);
    QCOMPARE(review.risky(), hidden > 0);
}

void PasteGuardTest::previewShowsHiddenCharacters() {
    QCOMPARE(paste_guard::preview(QString::fromUcs4(U"a\u202eb\u200b\U000e0072\r\nc")),
             QStringLiteral("a\\u{202E}b\\u{200B}\\u{E0072}\nc"));
    const QString family = QString::fromUcs4(U"\U0001f468\u200d\U0001f469");
    QCOMPARE(paste_guard::preview(family), family);
}

void PasteGuardTest::questionNamesWhatThePreviewLeavesOut() {
    // The cut falls inside a pair, which stays whole.
    const QString text =
        QString(19999, QLatin1Char('a')) + QString::fromUcs4(U"\U0001f600") + QStringLiteral("bc");
    const PasteReview review = paste_guard::review(text + QChar(0x202e), true, 100);
    QCOMPARE(review.unshownCharacters, 4);
    QCOMPARE(paste_guard::preview(text), QString(19999, QLatin1Char('a')) + QChar(0x2026));

    QWidget window;
    auto* dialog = askBeforePaste(&window, text + QChar(0x202e), review, [](PasteChoice) {});
    const auto* reasons = dialog->findChild<QLabel*>(QStringLiteral("pasteReasons"));
    QVERIFY(reasons != nullptr);
    QVERIFY2(reasons->text().contains(QStringLiteral("4 more characters are not shown")),
             qPrintable(reasons->text()));
    QVERIFY(reasons->text().contains(QStringLiteral("1 invisible or direction-changing")));
    dialog->reject();
}

void PasteGuardTest::settingsKeepBounds() {
    QSettings settings;
    QCOMPARE(PasteGuardSettings::load(), PasteGuardSettings{});
    settings.setValue(QStringLiteral("terminal/pasteLineLimit"), 0);
    QCOMPARE(PasteGuardSettings::load().lineLimit, PasteGuardSettings::minimumLineLimit);
    settings.setValue(QStringLiteral("terminal/pasteLineLimit"), QStringLiteral("many"));
    QCOMPARE(PasteGuardSettings::load().lineLimit, PasteGuardSettings{}.lineLimit);
    const PasteGuardSettings saved{.ask = false, .lineLimit = 7};
    saved.save();
    QCOMPARE(PasteGuardSettings::load(), saved);
}

void PasteGuardTest::sessionFollowsBracketedPaste() {
    TerminalSession session;
    QSignalSpy input(&session, &TerminalSession::inputGenerated);
    QVERIFY(!session.bracketedPasteEnabled());
    session.feedOutput("\x1b[?2004h");
    QVERIFY(session.bracketedPasteEnabled());
    session.feedOutput("\x1b[?2004l");
    QVERIFY(!session.bracketedPasteEnabled());
    // Asking sends nothing to the program.
    QCOMPARE(input.count(), 0);
}

void PasteGuardTest::sessionNeverSendsAnEarlyPasteEnd() {
    TerminalSession session;
    session.feedOutput("\x1b[?2004h");
    QByteArray sent;
    connect(&session, &TerminalSession::inputGenerated, this,
            [&sent](const QByteArray& bytes) { sent += bytes; });
    session.sendPaste(QStringLiteral("a\x1b[201~b\x03") + QChar(0x9b) + QStringLiteral("201~c\n"));
    QCOMPARE(sent, QByteArray("\x1b[200~a[201~b201~c\n\x1b[201~"));
    sent.clear();
    session.sendPaste(QStringLiteral("\x1b\x03"));
    QCOMPARE(sent, QByteArray());
}

namespace {

// A terminal in a window, the clipboard, and what the program receives.
struct PasteFixture final {
    PasteFixture() {
        QObject::connect(&session, &TerminalSession::inputGenerated, &window,
                         [this](const QByteArray& bytes) { sent += bytes; });
        view = new TerminalView(session, &window);
        window.resize(800, 600);
        view->resize(800, 600);
        window.show();
        PasteGuardSettings{}.save();
    }

    void paste(const QString& text) {
        QApplication::clipboard()->setText(text);
        sent.clear();
        view->pasteClipboard();
    }

    // The open question; an answered one only waits for its deferred deletion.
    [[nodiscard]] QWidget* question() const {
        for (auto* dialog : window.findChildren<QWidget*>(QStringLiteral("pasteQuestion")))
            if (dialog->isVisibleTo(&window))
                return dialog;
        return nullptr;
    }

    void answer(const char* button) const {
        question()->findChild<QAbstractButton*>(QLatin1StringView(button))->click();
    }

    QByteArray sent;
    TerminalSession session;
    QWidget window;
    TerminalView* view{nullptr};
};

} // namespace

void PasteGuardTest::viewAsksBeforeRiskyPaste_data() {
    QTest::addColumn<bool>("bracketed");
    QTest::addColumn<bool>("ask");
    QTest::addColumn<QString>("text");
    QTest::addColumn<bool>("asks");
    QTest::addColumn<QByteArray>("sent");
    const QString lines = QStringLiteral("a\nb");
    const QString escape = QStringLiteral("a\x1b[201~b");
    QTest::newRow("one line") << false << true << QStringLiteral("a") << false << QByteArray("a");
    QTest::newRow("lines, plain shell") << false << true << lines << true << QByteArray();
    QTest::newRow("lines, bracketed")
        << true << true << lines << false << QByteArray("\x1b[200~a\nb\x1b[201~");
    QTest::newRow("escape, bracketed") << true << true << escape << true << QByteArray();
    QTest::newRow("escape, question off")
        << true << false << escape << false << QByteArray("\x1b[200~a[201~b\x1b[201~");
    QTest::newRow("lines, question off") << false << false << lines << false << QByteArray("a\nb");
    QTest::newRow("too long, bracketed")
        << true << true << QStringLiteral("a\n").repeated(101) << true << QByteArray();
}

void PasteGuardTest::viewAsksBeforeRiskyPaste() {
    QFETCH(bool, bracketed);
    QFETCH(bool, ask);
    QFETCH(QString, text);
    PasteFixture terminal;
    PasteGuardSettings{.ask = ask}.save();
    if (bracketed)
        terminal.session.feedOutput("\x1b[?2004h");
    terminal.paste(text);
    QTEST(terminal.question() != nullptr, "asks");
    QTEST(terminal.sent, "sent");
}

void PasteGuardTest::viewPastesTheChosenForm() {
    PasteFixture terminal;
    const QString text = QStringLiteral("a\x1b\nb\n");
    terminal.paste(text);
    // Another paste while the question is open does not stack a second one.
    terminal.view->pasteClipboard();
    QCOMPARE(terminal.window.findChildren<QWidget*>(QStringLiteral("pasteQuestion")).size(), 1);
    terminal.answer("pasteCancel");
    QCOMPARE(terminal.sent, QByteArray());
    terminal.paste(text);
    terminal.answer("pasteAsOneLine");
    QCOMPARE(terminal.sent, QByteArray("a b"));
    terminal.paste(text);
    terminal.answer("pasteAccept");
    QCOMPARE(terminal.sent, QByteArray("a\nb\n"));
    QVERIFY(terminal.question() == nullptr);
}

void PasteGuardTest::viewPastesWindowsLineBreaks() {
    PasteFixture terminal;
    // The Windows clipboard hands CRLF over as LF; elsewhere it stays CRLF. Either way it is
    // one line break: two lines, and no control character to warn about.
    const QString text = QStringLiteral("a\r\nb");
    const auto sentLines = [&terminal] { return QByteArray(terminal.sent).replace("\r\n", "\n"); };
    terminal.paste(text);
    QVERIFY(terminal.question() != nullptr);
    QCOMPARE(terminal.sent, QByteArray());
    QCOMPARE(terminal.window.findChild<faifo::Dialog*>(QStringLiteral("pasteQuestion"))->title(),
             QStringLiteral("Paste 2 lines?"));
    const auto* reasons = terminal.question()->findChild<QLabel*>(QStringLiteral("pasteReasons"));
    QVERIFY(!reasons->text().contains(QStringLiteral("control character")));
    terminal.answer("pasteAccept");
    QCOMPARE(sentLines(), QByteArray("a\nb"));
    terminal.paste(text);
    terminal.answer("pasteAsOneLine");
    QCOMPARE(terminal.sent, QByteArray("a b"));

    terminal.session.feedOutput("\x1b[?2004h");
    terminal.paste(text);
    QVERIFY(terminal.question() == nullptr);
    QCOMPARE(sentLines(), QByteArray("\x1b[200~a\nb\x1b[201~"));
}

void PasteGuardTest::viewAsksAgainWhenLinesWouldNowRun() {
    PasteFixture terminal;
    terminal.session.feedOutput("\x1b[?2004h");
    terminal.paste(QStringLiteral("a\x1b\nb"));
    terminal.session.feedOutput("\x1b[?2004l");
    terminal.answer("pasteAccept");
    QCOMPARE(terminal.sent, QByteArray());
    QVERIFY(terminal.question() != nullptr);
    const auto* reasons = terminal.question()->findChild<QLabel*>(QStringLiteral("pasteReasons"));
    QVERIFY(reasons->text().contains(QStringLiteral("line break")));
    terminal.answer("pasteAccept");
    QCOMPARE(terminal.sent, QByteArray("a\nb"));
    QVERIFY(terminal.question() == nullptr);
}

void PasteGuardTest::questionClosesWithItsView() {
    PasteFixture terminal;
    terminal.paste(QStringLiteral("a\nb"));
    QVERIFY(terminal.question() != nullptr);
    delete std::exchange(terminal.view, nullptr);
    QVERIFY(terminal.question() == nullptr);
    QCOMPARE(terminal.sent, QByteArray());

    // Closing the whole window with the question open is as safe.
    PasteFixture closed;
    closed.paste(QStringLiteral("a\nb"));
    QVERIFY(closed.question() != nullptr);
}

void PasteGuardTest::questionOffersThreeChoices() {
    QWidget window;
    window.resize(800, 600);
    window.show();
    const QString text = QStringLiteral("a\nb\x1b\n");
    const PasteReview review = paste_guard::review(text, false, 100);
    const auto choose = [&](const char* button) {
        std::optional<PasteChoice> answer;
        auto* dialog =
            askBeforePaste(&window, text, review, [&answer](PasteChoice c) { answer = c; });
        if (button != nullptr)
            dialog->findChild<QAbstractButton*>(QLatin1StringView(button))->click();
        else
            dialog->reject();
        return answer;
    };
    QCOMPARE(choose("pasteAccept"), PasteChoice::Paste);
    QCOMPARE(choose("pasteAsOneLine"), PasteChoice::PasteAsOneLine);
    QCOMPARE(choose("pasteCancel"), PasteChoice::Cancel);
    QCOMPARE(choose(nullptr), PasteChoice::Cancel);

    auto* dialog = askBeforePaste(&window, text, review, [](PasteChoice) {});
    QCOMPARE(dialog->title(), QStringLiteral("Paste 2 lines?"));
    QCOMPARE(dialog->findChild<faifo::TextArea*>(QStringLiteral("pastePreview"))->text(),
             paste_guard::preview(text));
    const QString reasons = dialog->findChild<QLabel*>(QStringLiteral("pasteReasons"))->text();
    QVERIFY(reasons.contains(QStringLiteral("line break")));
    QVERIFY(reasons.contains(QStringLiteral("1 control character")));
}

void PasteGuardTest::questionStartsOnCancel() {
    QWidget window;
    window.resize(800, 600);
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    const QString text = QStringLiteral("a\nb");
    std::optional<PasteChoice> answer;
    auto* dialog = askBeforePaste(&window, text, paste_guard::review(text, false, 100),
                                  [&answer](PasteChoice c) { answer = c; });
    auto* cancel = dialog->findChild<QAbstractButton*>(QStringLiteral("pasteCancel"));
    QVERIFY(cancel->hasFocus());
    QTest::keyClick(cancel, Qt::Key_Return);
    QCOMPARE(answer, PasteChoice::Cancel);
}

void PasteGuardTest::questionDisablesOneLineForOneLine() {
    QWidget window;
    window.resize(800, 600);
    window.show();
    const QString text = QStringLiteral("a\x1b[201~");
    auto* dialog =
        askBeforePaste(&window, text, paste_guard::review(text, true, 100), [](PasteChoice) {});
    QVERIFY(!dialog->findChild<QAbstractButton*>(QStringLiteral("pasteAsOneLine"))->isEnabled());
}

void PasteGuardTest::formSavesEachChange() {
    PasteGuardSettings{.ask = true, .lineLimit = 7}.save();
    PasteSettingsForm form;
    auto* ask = form.findChild<QAbstractButton*>(QStringLiteral("askBeforeRiskyPaste"));
    auto* limit = form.findChild<QComboBox*>(QStringLiteral("pasteLineLimit"));
    QCOMPARE(limit->currentData().toInt(), 7);
    limit->setCurrentIndex(limit->findData(250));
    QCOMPARE(PasteGuardSettings::load().lineLimit, 250);
    ask->click();
    QVERIFY(!PasteGuardSettings::load().ask);
    QVERIFY(!limit->isEnabled());
    form.resetToDefaults();
    QCOMPARE(PasteGuardSettings::load(), PasteGuardSettings{});
}

} // namespace faifocode

QTEST_MAIN(faifocode::PasteGuardTest)
#include "PasteGuardTest.moc"
