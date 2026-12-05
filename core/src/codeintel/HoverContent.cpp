#include "codeintel/HoverContent.h"

#include <QRegularExpression>

#include <algorithm>

namespace ketplus::codeintel {
namespace {

// The lines of a comment without `/**`, `*/`, `//` and a leading `*`.
QStringList commentLines(const QString& comment) {
    QString body = comment.trimmed();
    QStringList lines;
    for (QString line : body.split(QLatin1Char('\n'))) {
        line = line.trimmed();
        if (line.startsWith(QStringLiteral("/**")))
            line = line.mid(3);
        else if (line.startsWith(QStringLiteral("/*")))
            line = line.mid(2);
        else if (line.startsWith(QStringLiteral("///")))
            line = line.mid(3);
        else if (line.startsWith(QStringLiteral("//")))
            line = line.mid(2);
        if (line.endsWith(QStringLiteral("*/")))
            line.chop(2);
        line = line.trimmed();
        if (line.startsWith(QLatin1Char('*')))
            line = line.mid(1);
        if (line.startsWith(QLatin1Char(' ')))
            line = line.mid(1);
        lines.append(line.trimmed().isEmpty() ? QString() : line.trimmed());
    }
    while (!lines.isEmpty() && lines.first().isEmpty())
        lines.removeFirst();
    while (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    return lines;
}

struct Tag final {
    QString name;
    QString text;
};

// A JSDoc `@param` name, with its type and brackets removed: `{string} [name=x]` -> `name`.
std::pair<QString, QString> splitParameter(QString text) {
    text = text.trimmed();
    if (text.startsWith(QLatin1Char('{'))) {
        const int close = text.indexOf(QLatin1Char('}'));
        text = close < 0 ? QString() : text.mid(close + 1).trimmed();
    }
    const int space = text.indexOf(QRegularExpression(QStringLiteral("\\s")));
    QString name = space < 0 ? text : text.left(space);
    QString rest = space < 0 ? QString() : text.mid(space + 1).trimmed();
    if (name.startsWith(QLatin1Char('[')))
        name = name.mid(1).section(QLatin1Char('='), 0, 0).remove(QLatin1Char(']'));
    if (rest.startsWith(QStringLiteral("- ")))
        rest = rest.mid(2);
    return {name, rest};
}

// A fence's info string as the code block's language: scip-typescript writes `ts`.
QString fenceLanguage(const QString& info) {
    if (info == u"ts" || info == u"tsx")
        return QStringLiteral("typescript");
    if (info == u"js" || info == u"jsx")
        return QStringLiteral("javascript");
    return info;
}

} // namespace

QString docCommentMarkdown(const QString& comment, const QString& onlyParameter) {
    const QStringList lines = commentLines(comment);
    QStringList prose;
    QList<Tag> tags;
    for (const QString& line : lines) {
        if (line.startsWith(QLatin1Char('@'))) {
            const int space = line.indexOf(QLatin1Char(' '));
            tags.append({space < 0 ? line.mid(1) : line.mid(1, space - 1),
                         space < 0 ? QString() : line.mid(space + 1).trimmed()});
        } else if (!tags.isEmpty()) {
            tags.last().text +=
                (line.isEmpty() ? QStringLiteral("\n") : QStringLiteral(" ")) + line;
        } else {
            prose.append(line);
        }
    }
    if (!onlyParameter.isEmpty()) {
        for (const Tag& tag : tags) {
            if (tag.name != u"param" && tag.name != u"arg" && tag.name != u"argument")
                continue;
            const auto [name, text] = splitParameter(tag.text);
            if (name == onlyParameter)
                return text;
        }
        return {};
    }
    QString markdown = prose.join(QLatin1Char('\n')).trimmed();
    QStringList rendered;
    for (const Tag& tag : tags) {
        if (tag.name == u"param" || tag.name == u"arg" || tag.name == u"argument") {
            const auto [name, text] = splitParameter(tag.text);
            rendered.append(
                QStringLiteral("*@param* `%1`%2")
                    .arg(name, text.isEmpty() ? QString() : QStringLiteral(" — ") + text));
        } else if (tag.name == u"returns" || tag.name == u"return") {
            rendered.append(QStringLiteral("*@returns*") +
                            (tag.text.isEmpty() ? QString() : QStringLiteral(" — ") + tag.text));
        } else {
            rendered.append(QStringLiteral("*@%1*").arg(tag.name) +
                            (tag.text.isEmpty() ? QString() : QStringLiteral(" — ") + tag.text));
        }
    }
    if (!rendered.isEmpty()) {
        if (!markdown.isEmpty())
            markdown += QStringLiteral("\n\n");
        markdown += rendered.join(QStringLiteral("\n\n"));
    }
    return markdown;
}

QString trimCode(const QString& code) {
    QStringList lines = code.trimmed().split(QLatin1Char('\n'));
    // Lines after the first keep their indentation relative to the least indented of them.
    int common = -1;
    for (int i = 1; i < lines.size(); ++i) {
        const QString& line = lines.at(i);
        if (line.trimmed().isEmpty())
            continue;
        int indent = 0;
        while (indent < line.size() && line.at(indent).isSpace())
            ++indent;
        common = common < 0 ? indent : std::min(common, indent);
    }
    if (common > 0) {
        for (int i = 1; i < lines.size(); ++i)
            lines[i] = lines[i].mid(std::min(common, int(lines[i].size())));
    }
    if (lines.size() > maxHoverCodeLines) {
        lines = lines.mid(0, maxHoverCodeLines - 1);
        lines.append(QStringLiteral("…"));
    }
    return lines.join(QLatin1Char('\n'));
}

HoverContent localHover(const LocalHoverInput& input) {
    HoverContent content;
    content.language = input.language;
    using Kind = LocalHoverInput::Kind;
    switch (input.kind) {
    case Kind::parameter:
        content.code = QStringLiteral("(parameter) ") + input.signature.simplified();
        content.markdown = docCommentMarkdown(input.comment, input.name);
        break;
    case Kind::variable:
    case Kind::function:
    case Kind::classType:
    case Kind::type:
    case Kind::import: {
        QString signature = input.signature;
        // A declaration without its keyword (one of several declarators): say what it is.
        if (input.kind == Kind::variable && !signature.startsWith(QStringLiteral("const ")) &&
            !signature.startsWith(QStringLiteral("let ")) &&
            !signature.startsWith(QStringLiteral("var ")) &&
            !signature.startsWith(QStringLiteral("catch")) &&
            !signature.startsWith(QStringLiteral("for")))
            signature = QStringLiteral("(local) ") + signature;
        content.code = trimCode(signature);
        content.markdown = docCommentMarkdown(input.comment);
        break;
    }
    }
    return content;
}

HoverContent scipHover(const ScipSymbol& symbol, const QString& fallbackLanguage) {
    HoverContent content;
    content.code = trimCode(QString::fromStdString(symbol.signature));
    content.language = symbol.signatureLanguage.empty()
                           ? fallbackLanguage
                           : QString::fromStdString(symbol.signatureLanguage);
    QStringList parts;
    static const QRegularExpression fence(QStringLiteral("^```(\\w*)\\n([\\s\\S]*?)\\n?```$"));
    for (const std::string& entry : symbol.documentation) {
        const QString text = QString::fromStdString(entry).trimmed();
        if (text.isEmpty())
            continue;
        const auto match = fence.match(text);
        if (match.hasMatch()) {
            // scip-typescript puts the signature first, in a fence.
            if (content.code.isEmpty()) {
                content.code = trimCode(match.captured(2));
                if (!match.captured(1).isEmpty())
                    content.language = fenceLanguage(match.captured(1));
                continue;
            }
            if (match.captured(2).simplified() == content.code.simplified())
                continue;
        }
        parts.append(text);
    }
    if (content.code.isEmpty() && !symbol.displayName.empty())
        content.code = QString::fromStdString(symbol.displayName);
    content.markdown = parts.join(QStringLiteral("\n\n"));
    return content;
}

} // namespace ketplus::codeintel
