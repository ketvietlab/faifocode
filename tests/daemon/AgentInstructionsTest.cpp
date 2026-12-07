#include "agents/AgentInstructions.h"

#include <QtTest>

using namespace ketplus::daemon;

class AgentInstructionsTest final : public QObject {
    Q_OBJECT
  private slots:
    void everyConversationIsAskedForReadableCommands() {
        const QString commands = agent_messaging::commandInstructions();
        QVERIFY(commands.startsWith(QStringLiteral("[FaifoCode commands]")));
        QVERIFY(commands.endsWith(QStringLiteral("[/FaifoCode commands]")));
        // One step per line, a comment above each block, and comments that never change
        // what runs.
        QVERIFY(commands.contains(QStringLiteral("each step on its own line")));
        QVERIFY(commands.contains(QStringLiteral("# comment")));
        QVERIFY(commands.contains(QStringLiteral("never inside a quoted string or a heredoc")));
        // The tool instructions every conversation receives carry it, once.
        const QString instructions = agent_messaging::toolInstructions();
        QCOMPARE(instructions.count(QStringLiteral("[FaifoCode commands]")), 1);
        QVERIFY(instructions.endsWith(commands));
    }
};

QTEST_GUILESS_MAIN(AgentInstructionsTest)
#include "AgentInstructionsTest.moc"
