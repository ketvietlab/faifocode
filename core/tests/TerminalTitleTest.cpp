// How a terminal tab is named: the user's text, what a program sets and the parts shown beside it.
#include "terminal/TerminalTitle.h"
#include "terminal/TerminalSession.h"

#include <QSignalSpy>

#include <QtTest>

using namespace faifocode;

namespace {

TerminalTitleSource running(const QString& command) {
    return {.programTitle = QStringLiteral("editor"),
            .folderName = QStringLiteral("project"),
            .runningCommand = command,
            .columns = 120,
            .rows = 32,
            .exitCode = {}};
}

QString shown(const TerminalTitleParts parts, const QString& command) {
    return terminalTitle({.customTitle = {}, .parts = parts}, running(command));
}

} // namespace

class TerminalTitleTest final : public QObject {
    Q_OBJECT

  private slots:
    void aSessionLimitsTheTitleAProgramSets() {
        TerminalSession session;
        QSignalSpy titles(&session, &TerminalSession::titleChanged);
        const auto title = [&titles] { return titles.takeLast().at(0).toString(); };

        // Pieces as they arrive, one character cut in half.
        session.feedOutput("\x1b]2;Ti\xe1\xba");
        session.feedOutput("\xbfng Vi\xe1\xbb\x87t\x07");
        QCOMPARE(titles.size(), 1);
        QCOMPARE(title(), QString::fromUtf8("Ti\xe1\xba\xbfng Vi\xe1\xbb\x87t"));

        session.feedOutput("\x1b]2;" + QByteArray(4096, 'a') + "\x07");
        QCOMPARE(titles.size(), 1);
        QCOMPARE(title(), QString(4096, QLatin1Char('a')));

        session.feedOutput("\x1b]2;" + QByteArray(4097, 'a') + "\x07");
        session.feedOutput("\x1b]2;" + QByteArray(3000, 'b'));
        session.feedOutput(QByteArray(3000, 'b'));
        session.feedOutput("tail\x07");
        QCOMPARE(titles.size(), 0);

        session.feedOutput("\x1b]2;after\x07");
        QCOMPARE(title(), QStringLiteral("after"));
    }
    void aProgramNamesTheTabUntilTheUserDoes() {
        TerminalTitleSettings settings;
        TerminalTitleSource source = running({});
        QCOMPARE(terminalTitle(settings, source), QStringLiteral("editor"));
        source.programTitle.clear();
        QCOMPARE(terminalTitle(settings, source), QStringLiteral("project"));

        settings.customTitle = QStringLiteral("API server");
        source.programTitle = QStringLiteral("something else");
        QCOMPARE(terminalTitle(settings, source), QStringLiteral("API server"));
        settings.parts |= TerminalTitlePart::Dimensions;
        QCOMPARE(terminalTitle(settings, source), QStringLiteral("API server — 120 × 32"));
    }

    // What a tab may show in place of the title depends on this.
    void knowsWhetherTheUserChose() {
        TerminalTitleSettings settings;
        QVERIFY(!settings.isChosen());
        settings.customTitle = QStringLiteral(" \u202E ");
        QVERIFY(!settings.isChosen());
        settings.customTitle = QStringLiteral("API server");
        QVERIFY(settings.isChosen());
        settings = {};
        settings.parts |= TerminalTitlePart::Dimensions;
        QVERIFY(settings.isChosen());
        settings.parts = {};
        QVERIFY(settings.isChosen());
    }

    void showsTheChosenPartsInOrder() {
        using enum TerminalTitlePart;
        const QString command = QStringLiteral("/usr/local/bin/npm run dev");
        QCOMPARE(
            shown(ProgramTitle | WorkingFolder | ActiveProcess | Arguments | Dimensions, command),
            QStringLiteral("editor — project — npm run dev — 120 × 32"));
        QCOMPARE(shown(ActiveProcess, command), QStringLiteral("npm"));
        QCOMPARE(shown(Arguments, command), QStringLiteral("run dev"));
        // A folder that is already the title is not repeated.
        TerminalTitleSource untitled = running({});
        untitled.programTitle.clear();
        QCOMPARE(
            terminalTitle({.customTitle = {}, .parts = ProgramTitle | WorkingFolder}, untitled),
            QStringLiteral("project"));
    }

    void leavesOutTheCommandWhenNoneRuns() {
        using enum TerminalTitlePart;
        QCOMPARE(shown(ProgramTitle | ActiveProcess | Arguments, {}), QStringLiteral("editor"));
        QCOMPARE(shown(ActiveProcess | Arguments, {}), QStringLiteral("project"));
        QCOMPARE(shown({}, {}), QStringLiteral("project"));
    }

    void leavesOutVariablesSetForACommand_data() {
        QTest::addColumn<QString>("command");
        QTest::newRow("plain") << QStringLiteral("API_TOKEN=secret deploy --all");
        QTest::newRow("double quotes") << QStringLiteral("A=\"se \\\" cret\" B=1 deploy --all");
        QTest::newRow("single quotes") << QStringLiteral("A='se cret' /opt/deploy --all");
        QTest::newRow("escaped space") << QStringLiteral("A=se\\ cret deploy --all");
    }
    void leavesOutVariablesSetForACommand() {
        QFETCH(QString, command);
        QCOMPARE(shown(TerminalTitlePart::ActiveProcess | TerminalTitlePart::Arguments, command),
                 QStringLiteral("deploy --all"));
    }

    void untrustedTextStaysOneShortLine() {
        QCOMPARE(terminalTitleText(QStringLiteral("a\x1b]0;b\n\tc\u202Ed\u0007")),
                 QStringLiteral("a ]0;b cd"));
        QCOMPARE(terminalTitleText(QString(5000, QLatin1Char('x'))).size(), 120);
        // A path keeps its spaces and its length.
        QCOMPARE(terminalDrawableText(QStringLiteral("/a  b\n\u202Ec")), QStringLiteral("/a  b c"));
        const QString emoji = QString::fromUtf8("😀");
        QCOMPARE(terminalTitleText(QStringLiteral("x") + emoji, 2), QStringLiteral("x"));
        // Tag characters draw nothing and lie outside the first plane.
        QCOMPARE(terminalTitleText(QStringLiteral("a\U000E0041\U000E007Fb") + emoji),
                 QStringLiteral("ab") + emoji);
        QVERIFY(shown(TerminalTitlePart::Arguments,
                      QStringLiteral("run ") + QString(5000, QLatin1Char('y')))
                    .size() <= 80);
    }

    void anEndedShellIsAlwaysShown() {
        TerminalTitleSource source = running(QStringLiteral("npm run dev"));
        source.exitCode = 1;
        QCOMPARE(terminalTitle({}, source), QStringLiteral("Exited (1)"));
        QCOMPARE(terminalTitle({.customTitle = QStringLiteral("API server"),
                                .parts = TerminalTitlePart::ActiveProcess},
                               source),
                 QStringLiteral("API server — Exited (1)"));
    }

    void aShellThatEndedUnseenIsShownToo() {
        TerminalTitleSource source = running(QStringLiteral("npm run dev"));
        source.ended = true;
        QCOMPARE(terminalTitle({}, source), QStringLiteral("Ended"));
    }
};

QTEST_GUILESS_MAIN(TerminalTitleTest)
#include "TerminalTitleTest.moc"
