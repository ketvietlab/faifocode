#include "terminal/PasteGuard.h"
#include "terminal/PasteQuestion.h"
#include "terminal/PasteSettingsForm.h"
#include "terminal/TerminalSession.h"

#include "FaifoDialog.h"
#include "FaifoTextArea.h"

#include <QAbstractButton>
#include <QComboBox>
#include <QLabel>
#include <QSettings>
#include <QSignalSpy>
#include <QtTest>

#include <optional>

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
    void settingsKeepBounds();
    void sessionFollowsBracketedPaste();
    void sessionNeverSendsAnEarlyPasteEnd();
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
