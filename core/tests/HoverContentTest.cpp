#include "editor/HoverContent.h"

#include <QtTest>

using namespace faifocode;

class HoverContentTest final : public QObject {
    Q_OBJECT

  private slots:
    void docCommentsBecomeMarkdown() {
        const QString comment = QStringLiteral("/**\n"
                                               " * Adds two numbers.\n"
                                               " *\n"
                                               " * @param {number} a - the first\n"
                                               " * @param [b=1] the second,\n"
                                               " *   continued\n"
                                               " * @returns the sum\n"
                                               " */");
        QCOMPARE(docCommentMarkdown(comment),
                 QStringLiteral("Adds two numbers.\n\n"
                                "*@param* `a` — the first\n\n"
                                "*@param* `b` — the second, continued\n\n"
                                "*@returns* — the sum"));
        QCOMPARE(docCommentMarkdown(comment, QStringLiteral("b")),
                 QStringLiteral("the second, continued"));
        QCOMPARE(docCommentMarkdown(comment, QStringLiteral("c")), QString());
        QCOMPARE(docCommentMarkdown(QStringLiteral("// one\n// two")), QStringLiteral("one\ntwo"));
    }

    void localHoverReadsAsWritten() {
        LocalHoverInput parameter;
        parameter.kind = LocalHoverInput::Kind::parameter;
        parameter.name = QStringLiteral("name");
        parameter.signature = QStringLiteral("name:   string");
        parameter.comment = QStringLiteral("/** @param name who to greet */");
        parameter.language = QStringLiteral("typescript");
        HoverContent content = localHover(parameter);
        QCOMPARE(content.code, QStringLiteral("(parameter) name: string"));
        QCOMPARE(content.markdown, QStringLiteral("who to greet"));
        QCOMPARE(content.language, QStringLiteral("typescript"));

        LocalHoverInput function;
        function.kind = LocalHoverInput::Kind::function;
        function.signature =
            QStringLiteral("function f(\n        a: number,\n        b: string\n    ): void");
        function.comment = QStringLiteral("/** Does f. */");
        content = localHover(function);
        QCOMPARE(content.code,
                 QStringLiteral("function f(\n    a: number,\n    b: string\n): void"));
        QCOMPARE(content.markdown, QStringLiteral("Does f."));

        LocalHoverInput declarator;
        declarator.signature = QStringLiteral("second = 2");
        QCOMPARE(localHover(declarator).code, QStringLiteral("(local) second = 2"));
    }

    void trimCodeCutsLongCode() {
        QStringList lines;
        for (int i = 0; i < 30; ++i)
            lines << QStringLiteral("line %1").arg(i);
        const QStringList trimmed =
            trimCode(lines.join(QLatin1Char('\n'))).split(QLatin1Char('\n'));
        QCOMPARE(trimmed.size(), maxHoverCodeLines);
        QCOMPARE(trimmed.last(), QStringLiteral("…"));
    }
};

QTEST_GUILESS_MAIN(HoverContentTest)
#include "HoverContentTest.moc"
