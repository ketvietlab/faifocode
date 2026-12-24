// What a finished command says in a notification, and the settings that decide whether it does.
#include "terminal/notice/CommandNotice.h"

#include <QDateTime>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace faifocode {
namespace {

using Mode = CommandNoticeSettings::Mode;

TerminalCommand finished(const QString& text, const std::optional<int> exitCode,
                         const qint64 seconds) {
    TerminalCommand command;
    command.command = text;
    command.commandIsExact = true;
    command.exitCode = exitCode;
    command.finishedAt = QDateTime::currentDateTimeUtc();
    command.finishedAtIsExact = true;
    command.startedAt = command.finishedAt.addSecs(-seconds);
    return command;
}

} // namespace

class CommandNoticeTest final : public QObject {
    Q_OBJECT

  private slots:
    void namesTheCommandTheExitCodeAndTheDuration() {
        const CommandNotice failed = commandNotice(finished(QStringLiteral("make all"), 2, 72));
        QCOMPARE(failed.title, QStringLiteral("Command failed"));
        QCOMPARE(failed.command, QStringLiteral("make all"));
        QCOMPARE(failed.result, QStringLiteral("Exit code 2 after 1 min 12 s"));

        const CommandNotice succeeded = commandNotice(finished(QStringLiteral("make"), 0, 12));
        QCOMPARE(succeeded.title, QStringLiteral("Command succeeded"));
        QCOMPARE(succeeded.result, QStringLiteral("Exit code 0 after 12 s"));

        const CommandNotice unknown =
            commandNotice(finished(QStringLiteral("make"), std::nullopt, 7500));
        QCOMPARE(unknown.title, QStringLiteral("Command finished"));
        QCOMPARE(unknown.result, QStringLiteral("Ran for 2 h 5 min"));
    }

    void showsTheCommandAsOneShortPlainLine() {
        const auto shown = [](const QString& text) {
            return commandNotice(finished(text, 0, 12)).command;
        };
        QCOMPARE(shown(QStringLiteral("  for f in *\n\tdo echo $f\ndone  ")),
                 QStringLiteral("for f in * do echo $f done"));
        // An escape character, and one that reverses the direction of what follows.
        QCOMPARE(shown(QStringLiteral("rm \x1b[31mx") + QChar(0x202e) + QStringLiteral("txt")),
                 QStringLiteral("rm [31mxtxt"));
        QCOMPARE(shown(QStringLiteral("<b>make</b>")), QStringLiteral("<b>make</b>"));

        const QString atLimit(CommandNotice::maximumCommandLength, QLatin1Char('a'));
        QCOMPARE(shown(atLimit), atLimit);
        const QString cut = shown(QString(4000, QLatin1Char('a')));
        QCOMPARE(cut.size(), CommandNotice::maximumCommandLength);
        QVERIFY(cut.endsWith(QChar(0x2026)));
        const QString emoji = shown(QStringLiteral("\U0001F680").repeated(400));
        QVERIFY(emoji.isValidUtf16());
        QVERIFY(emoji.size() <= CommandNotice::maximumCommandLength);
        QVERIFY(emoji.endsWith(QChar(0x2026)));
    }

    void leavesOutTextThatMayBeOutput() {
        TerminalCommand command = finished(QStringLiteral("secret output"), 1, 12);
        command.commandIsExact = false;
        const CommandNotice notice = commandNotice(command);
        QVERIFY(notice.command.isEmpty());
        QCOMPARE(notice.title, QStringLiteral("Command failed"));
        QCOMPARE(notice.result, QStringLiteral("Exit code 1 after 12 s"));
    }

    void aClockThatWentBackIsNoDuration() {
        QCOMPARE(commandMilliseconds(finished({}, 0, -60)), 0);
        QCOMPARE(commandMilliseconds(TerminalCommand{}), 0);
    }

    void theTimeItWasReadIsNoDuration() {
        TerminalCommand command = finished(QStringLiteral("make"), 0, 72);
        QCOMPARE(commandMilliseconds(command), 72000);
        command.finishedAtIsExact = false;
        QCOMPARE(commandMilliseconds(command), 0);
    }

    void settingsKeepValidValuesAndReplaceOthers() {
        const QTemporaryDir folder;
        QSettings settings(folder.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat);
        QCOMPARE(CommandNoticeSettings::load(settings), CommandNoticeSettings{});
        QCOMPARE(CommandNoticeSettings{}.mode, Mode::Notify);
        QCOMPARE(CommandNoticeSettings{}.seconds, 10);

        for (const Mode mode : {Mode::Off, Mode::Badge, Mode::Notify}) {
            const CommandNoticeSettings saved{mode, 45};
            saved.save(settings);
            QCOMPARE(CommandNoticeSettings::load(settings), saved);
        }
        settings.setValue(QStringLiteral("terminal/commandNotice"), QStringLiteral("loud"));
        settings.setValue(QStringLiteral("terminal/commandNoticeSeconds"), -5);
        QCOMPARE(CommandNoticeSettings::load(settings), (CommandNoticeSettings{Mode::Notify, 1}));
        settings.setValue(QStringLiteral("terminal/commandNoticeSeconds"), 1000000);
        QCOMPARE(CommandNoticeSettings::load(settings).seconds, 3600);
        settings.setValue(QStringLiteral("terminal/commandNoticeSeconds"), QStringLiteral("soon"));
        QCOMPARE(CommandNoticeSettings::load(settings).seconds, 10);
    }
};

} // namespace faifocode

QTEST_GUILESS_MAIN(faifocode::CommandNoticeTest)

#include "CommandNoticeTest.moc"
