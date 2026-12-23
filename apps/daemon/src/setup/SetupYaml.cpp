#include "setup/SetupYaml.h"

#include <QStringDecoder>
#include <QStringList>

#include <optional>

namespace faifocode::daemon::setup {
namespace {
constexpr int maximumDepth = 8;
constexpr int maximumLines = 4000;

int indentOf(const QString& line) {
    int indent = 0;
    while (indent < line.size() && line.at(indent) == u' ')
        ++indent;
    return indent;
}

bool isItem(const QString& text) { return text == u"-" || text.startsWith(u"- "); }

class Parser final {
  public:
    explicit Parser(const QString& text) : lines_(text.split(u'\n')) {
        for (QString& line : lines_)
            if (line.endsWith(u'\r'))
                line.chop(1);
    }

    YamlDocument parse() {
        YamlDocument document;
        if (lines_.size() > maximumLines) {
            fail(QStringLiteral("The file has too many lines."), maximumLines);
        } else {
            int indent = peek();
            if (indent == 0 && content(0).startsWith(u"---")) {
                if (withoutComment(content(0)) != u"---")
                    fail(QStringLiteral("Put the document's first line below ---."));
                ++at_;
                indent = peek();
            }
            if (indent >= 0 && error_.isEmpty())
                document.root = block(indent, 0);
            if (peek() >= 0 && error_.isEmpty())
                fail(QStringLiteral("This line does not belong to anything above it. Check its "
                                    "indentation."));
        }
        document.error = error_;
        document.line = errorLine_;
        return document;
    }

  private:
    // The indentation of the next line that has content; -1 at the end or after an error.
    int peek() {
        for (; at_ < lines_.size() && error_.isEmpty(); ++at_) {
            const QString& line = lines_.at(at_);
            const int indent = indentOf(line);
            if (indent == line.size() || line.at(indent) == u'#')
                continue;
            if (line.at(indent) == u'\t') {
                if (line.trimmed().isEmpty())
                    continue;
                fail(QStringLiteral("Indent with spaces, not tabs."));
                break;
            }
            return indent;
        }
        return -1;
    }

    [[nodiscard]] QString content(const int indent) const {
        return lines_.at(at_).mid(indent).trimmed();
    }

    void fail(const QString& message, const int line = 0) {
        if (!error_.isEmpty())
            return;
        error_ = message;
        errorLine_ = line > 0 ? line : at_ + 1;
    }

    static QString withoutComment(const QString& text) {
        for (qsizetype i = 0; i < text.size(); ++i)
            if (text.at(i) == u'#' && (i == 0 || text.at(i - 1).isSpace()))
                return text.left(i).trimmed();
        return text.trimmed();
    }

    // Reads a quoted scalar at the start of `text`; `after` is where it ends.
    std::optional<QString> quoted(const QString& text, qsizetype* after) {
        const QChar quote = text.at(0);
        QString value;
        for (qsizetype i = 1; i < text.size(); ++i) {
            const QChar c = text.at(i);
            if (c == quote) {
                if (quote == u'\'' && i + 1 < text.size() && text.at(i + 1) == u'\'') {
                    value += u'\'';
                    ++i;
                    continue;
                }
                *after = i + 1;
                return value;
            }
            if (quote == u'"' && c == u'\\') {
                if (++i >= text.size())
                    break;
                switch (text.at(i).unicode()) {
                case u'n':
                    value += u'\n';
                    break;
                case u't':
                    value += u'\t';
                    break;
                case u'"':
                case u'\\':
                case u'/':
                    value += text.at(i);
                    break;
                default:
                    fail(QStringLiteral("Only \\n, \\t, \\\", \\/ and \\\\ can be escaped in "
                                        "double quotes."));
                    return std::nullopt;
                }
                continue;
            }
            value += c;
        }
        fail(QStringLiteral("This quoted value is not closed on its line."));
        return std::nullopt;
    }

    // Where the value after a mapping key starts; -1 when `text` is no `key: value`.
    qsizetype keyEnd(const QString& text, QString* key) {
        if (text.isEmpty())
            return -1;
        if (text.at(0) == u'"' || text.at(0) == u'\'') {
            // A quoted scalar that is no key is read, and refused, as a value.
            const QString kept = error_;
            const int keptLine = errorLine_;
            qsizetype after = 0;
            const auto value = quoted(text, &after);
            error_ = kept;
            errorLine_ = keptLine;
            if (!value || after >= text.size() || text.at(after) != u':' ||
                (after + 1 < text.size() && !text.at(after + 1).isSpace()))
                return -1;
            *key = *value;
            return after + 1;
        }
        for (qsizetype i = 0; i < text.size(); ++i) {
            if (text.at(i) == u'#' && i > 0 && text.at(i - 1).isSpace())
                return -1;
            if (text.at(i) == u':' && (i + 1 == text.size() || text.at(i + 1).isSpace())) {
                *key = text.left(i).trimmed();
                return i + 1;
            }
        }
        return -1;
    }

    // A value written on the current line; moves past it.
    YamlNode inlineValue(const QString& text) {
        YamlNode node;
        node.line = at_ + 1;
        node.kind = YamlNode::Kind::Scalar;
        const QChar first = text.at(0);
        if (first == u'"' || first == u'\'') {
            qsizetype after = 0;
            if (const auto value = quoted(text, &after)) {
                node.scalar = *value;
                if (!withoutComment(text.mid(after)).isEmpty() ||
                    (after < text.size() && !text.at(after).isSpace()))
                    fail(QStringLiteral("Nothing can follow the closing quote."));
            }
        } else if (QStringView(u"[]{}&*!%@`>|,").contains(first)) {
            fail(first == u'>'
                     ? QStringLiteral("Folded blocks (>) are not supported. Use | instead.")
                     : QStringLiteral("A value cannot start with %1 here. Quote it, or write "
                                      "lists with one “- ” line per item.")
                           .arg(first));
        } else if (isItem(text)) {
            fail(QStringLiteral("Put the first list item on its own line."));
        } else {
            node.scalar = withoutComment(text);
            QString key;
            if (keyEnd(node.scalar, &key) >= 0)
                fail(QStringLiteral("Quote this value: it contains “: ”."));
            if (node.scalar == u"~" || node.scalar == u"null")
                node.kind = YamlNode::Kind::Null;
        }
        ++at_;
        return node;
    }

    // A `|` block below a line of indentation `parent`.
    YamlNode literal(const QString& header, const int parent) {
        YamlNode node;
        node.kind = YamlNode::Kind::Scalar;
        node.line = at_ + 1;
        const QString style = withoutComment(header);
        if (style != u"|" && style != u"|-") {
            fail(QStringLiteral("Only | and |- start a block of text."));
            return node;
        }
        ++at_;
        int indent = -1;
        QStringList text;
        for (; at_ < lines_.size(); ++at_) {
            const QString& line = lines_.at(at_);
            const int own = indentOf(line);
            if (own == line.size()) {
                text.append(indent >= 0 && own > indent ? line.mid(indent) : QString());
                continue;
            }
            if (own <= parent)
                break;
            if (indent < 0)
                indent = own;
            if (own < indent) {
                fail(QStringLiteral("This line is indented less than the block above it."));
                return node;
            }
            text.append(line.mid(indent));
        }
        while (!text.isEmpty() && text.constLast().trimmed().isEmpty())
            text.removeLast();
        node.scalar = text.join(u'\n');
        if (style == u"|" && !text.isEmpty())
            node.scalar += u'\n';
        return node;
    }

    YamlNode block(const int indent, const int depth) {
        YamlNode node;
        node.line = at_ + 1;
        if (depth > maximumDepth) {
            fail(QStringLiteral("The file is nested too deeply."));
            return node;
        }
        const QString text = content(indent);
        QString key;
        if (isItem(text))
            return sequence(indent, depth);
        if (keyEnd(text, &key) >= 0)
            return mapping(indent, depth);
        return inlineValue(text);
    }

    YamlNode sequence(const int indent, const int depth) {
        YamlNode node;
        node.kind = YamlNode::Kind::Sequence;
        node.line = at_ + 1;
        while (peek() == indent && isItem(content(indent))) {
            const QString rest = withoutComment(content(indent).mid(1));
            if (rest.startsWith(u'|')) {
                node.items.append(literal(content(indent).mid(1).trimmed(), indent));
                continue;
            }
            const int line = at_ + 1;
            if (rest.isEmpty()) {
                ++at_;
            } else {
                // "- key: value" is a mapping indented to its key.
                lines_[at_][indent] = u' ';
            }
            const int inner = peek();
            if (inner > indent) {
                node.items.append(block(inner, depth + 1));
            } else {
                node.items.append(YamlNode{YamlNode::Kind::Null, line, {}, {}, {}});
            }
        }
        if (peek() > indent)
            fail(QStringLiteral("This line is indented more than the list it follows."));
        return node;
    }

    YamlNode mapping(const int indent, const int depth) {
        YamlNode node;
        node.kind = YamlNode::Kind::Mapping;
        node.line = at_ + 1;
        while (peek() == indent && !isItem(content(indent))) {
            const QString text = content(indent);
            const int line = at_ + 1;
            QString key;
            const qsizetype end = keyEnd(text, &key);
            if (end < 0) {
                fail(QStringLiteral("A “key: value” line is expected here."));
                break;
            }
            if (key.isEmpty() || node.find(key)) {
                fail(key.isEmpty() ? QStringLiteral("This line has no key.")
                                   : QStringLiteral("“%1” is written twice.").arg(key));
                break;
            }
            const QString rest = text.mid(end).trimmed();
            YamlNode value;
            value.line = line;
            if (withoutComment(rest).isEmpty()) {
                ++at_;
                const int inner = peek();
                if (inner > indent || (inner == indent && isItem(content(indent))))
                    value = block(inner, depth + 1);
            } else if (rest.startsWith(u'|')) {
                value = literal(rest, indent);
            } else {
                value = inlineValue(rest);
            }
            if (!error_.isEmpty())
                break;
            node.entries.append({key, value});
        }
        if (peek() > indent)
            fail(QStringLiteral("This line is indented more than the values it follows."));
        return node;
    }

    QStringList lines_;
    int at_{0};
    QString error_;
    int errorLine_{0};
};
} // namespace

const YamlNode* YamlNode::find(const QString& key) const {
    for (const auto& entry : entries)
        if (entry.first == key)
            return &entry.second;
    return nullptr;
}

YamlDocument parseYaml(const QByteArray& bytes) {
    QStringDecoder decoder(QStringDecoder::Utf8);
    QString text = decoder(bytes);
    YamlDocument document;
    document.line = 1;
    if (decoder.hasError()) {
        document.error = QStringLiteral("The file is not UTF-8 text.");
        return document;
    }
    for (const QChar c : std::as_const(text)) {
        if (c == u'\n')
            ++document.line;
        if (c.unicode() < 0x20 && c != u'\n' && c != u'\r' && c != u'\t') {
            document.error = QStringLiteral("The file contains a control character.");
            return document;
        }
    }
    return Parser(text).parse();
}

} // namespace faifocode::daemon::setup
