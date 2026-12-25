#include "ui/theme/SchemeDocumentSyntax.h"
#include "FaifoSyntax.h"
#include "ui/EmphasisWeight.h"
#include <QRegularExpression>
#include <QSet>
#include <QTextBlock>
#include <QTextDocument>
namespace faifocode {
namespace {
// Programs and shell words that start a line of a shell script or session.
bool startsShellLine(const QString& line) {
    static const QSet<QString> words{
        "alias",  "apt",   "apt-get", "aws",       "awk",    "bash",    "break",     "brew",
        "cargo",  "case",  "cat",     "cd",        "chmod",  "chown",   "cmake",     "continue",
        "cp",     "ctest", "curl",    "do",        "docker", "done",    "echo",      "elif",
        "else",   "env",   "esac",    "eval",      "exec",   "exit",    "export",    "fi",
        "find",   "for",   "gcloud",  "gh",        "git",    "go",      "grep",      "head",
        "helm",   "if",    "kill",    "kubectl",   "ln",     "ls",      "make",      "mkdir",
        "mv",     "ninja", "node",    "npm",       "npx",    "open",    "pip",       "pip3",
        "pkill",  "pnpm",  "podman",  "printf",    "python", "python3", "read",      "return",
        "rm",     "rsync", "scp",     "sed",       "set",    "sh",      "shift",     "sleep",
        "source", "ssh",   "sudo",    "systemctl", "tail",   "tar",     "terraform", "test",
        "then",   "touch", "trap",    "unset",     "until",  "wait",    "wget",      "while",
        "xargs",  "yarn",  "zsh"};
    static const QRegularExpression assignment(QStringLiteral(R"(^[A-Za-z_][A-Za-z0-9_]*=)"));
    if (line.startsWith(QStringLiteral("$ ")) || line.startsWith(QStringLiteral("./")) ||
        line.startsWith(u'[') || assignment.match(line).hasMatch())
        return true;
    const auto word = line.section(u' ', 0, 0).section(u';', 0, 0);
    return words.contains(word);
}

// Whether an untagged code block reads as shell: most lines start a command or continue one.
bool looksLikeShell(const QStringList& lines) {
    int commands = 0;
    int counted = 0;
    bool continued = false;
    for (const auto& raw : lines) {
        const auto line = raw.trimmed();
        const bool continues = continued;
        continued = line.endsWith(u'\\');
        if (line.isEmpty() || line.startsWith(u'#'))
            continue;
        ++counted;
        if (continues || startsShellLine(line))
            ++commands;
    }
    return commands > 0 && commands * 5 >= counted * 4;
}

QString roleName(faifo::SyntaxRole role) {
    switch (role) {
    case faifo::SyntaxRole::Keyword:
        return QStringLiteral("keyword");
    case faifo::SyntaxRole::String:
        return QStringLiteral("string");
    case faifo::SyntaxRole::Number:
        return QStringLiteral("number");
    case faifo::SyntaxRole::Type:
        return QStringLiteral("type");
    case faifo::SyntaxRole::Comment:
        return QStringLiteral("comment");
    case faifo::SyntaxRole::Attribute:
        return QStringLiteral("attribute");
    }
    return {};
}

class SchemeDocumentSyntax final : public QSyntaxHighlighter {
  public:
    explicit SchemeDocumentSyntax(QTextDocument* document) : QSyntaxHighlighter(document) {
        setObjectName(QStringLiteral("ketSchemeDocumentSyntax"));
    }
    void update(const ColorScheme& scheme, bool enabled) {
        const bool plainForeground = scheme.editor.value(QStringLiteral("fg")) !=
                                     scheme.ui.value(QStringLiteral("chrome.textMain"));
        if (styles_ == scheme.syntax && foreground_ == scheme.editor.value(QStringLiteral("fg")) &&
            plainForeground_ == plainForeground && enabled_ == enabled)
            return;
        styles_ = scheme.syntax;
        // Callers may retain a mutable reference to an authored role across a
        // preview. Keep our cache independent of that reference as well.
        styles_.detach();
        foreground_ = scheme.editor.value(QStringLiteral("fg"));
        enabled_ = enabled;
        plainForeground_ = plainForeground;
        rehighlight();
    }

  protected:
    void highlightBlock(const QString& text) override {
        const auto format = currentBlock().blockFormat();
        if (!enabled_ || !format.hasProperty(QTextFormat::BlockCodeLanguage)) {
            setCurrentBlockState(0);
            return;
        }
        const auto previous = currentBlock().previous().blockFormat();
        int state = previous.property(QTextFormat::BlockCodeLanguage) ==
                            format.property(QTextFormat::BlockCodeLanguage)
                        ? qMax(0, previousBlockState())
                        : 0;
        // Preserve the legacy sparse formatting for default code blocks. A
        // full-line range is needed only for an independent editor foreground.
        if (plainForeground_)
            setFormat(0, int(text.size()), foreground_);
        const auto spans = faifo::highlightLine(
            text, format.property(QTextFormat::BlockCodeLanguage).toString(), state);
        for (const auto& span : spans) {
            const auto style = styles_.value(roleName(span.role));
            QTextCharFormat format;
            if (style.fg)
                format.setForeground(*style.fg);
            // Fresh ranges remove former overrides; unstyled built-ins retain
            // their original code-block font (including its medium weight).
            if (style.bold.value_or(false))
                format.setFontWeight(blockEmphasisWeight());
            if (style.italic.value_or(false))
                format.setFontItalic(true);
            if (style.underline.value_or(false))
                format.setFontUnderline(true);
            setFormat(int(span.start), int(span.length), format);
        }
        setCurrentBlockState(state);
    }

  private:
    // Code blocks name their own family; the weight follows it (ui/EmphasisWeight.h).
    [[nodiscard]] int blockEmphasisWeight() const {
        const auto fragment = currentBlock().begin();
        const QTextCharFormat format =
            fragment.atEnd() ? currentBlock().charFormat() : fragment.fragment().charFormat();
        return emphasisWeight(format.font().resolve(document()->defaultFont()));
    }

    QMap<QString, SyntaxStyle> styles_;
    QColor foreground_;
    bool enabled_{false};
    bool plainForeground_{false};
};
} // namespace
void applySchemeDocumentSyntax(QTextDocument* document, const ColorScheme& scheme, bool enabled) {
    auto* highlighter = document->findChild<QSyntaxHighlighter*>(
        QStringLiteral("ketSchemeDocumentSyntax"), Qt::FindDirectChildrenOnly);
    if (!highlighter)
        highlighter = new SchemeDocumentSyntax(document);
    static_cast<SchemeDocumentSyntax*>(highlighter)->update(scheme, enabled);
}

QString tagShellFences(const QString& markdown) {
    if (!markdown.contains(QStringLiteral("```")) && !markdown.contains(QStringLiteral("~~~")))
        return markdown;
    static const QRegularExpression opening(QStringLiteral(R"(^(\s*)(`{3,}|~{3,})(.*)$)"));
    QStringList lines = markdown.split(u'\n');
    bool changed = false;
    for (qsizetype index = 0; index < lines.size(); ++index) {
        const auto fence = opening.match(lines.at(index));
        if (!fence.hasMatch())
            continue;
        const QString marker = fence.captured(2);
        const QString info = fence.captured(3).trimmed();
        // A backtick fence's info string cannot contain a backtick: "```a```" is a code span.
        if (marker.front() == u'`' && info.contains(u'`'))
            continue;
        qsizetype end = index + 1;
        for (; end < lines.size(); ++end) {
            const QString closing = lines.at(end).trimmed();
            if (closing.size() >= marker.size() &&
                closing == QString(closing.size(), marker.front()))
                break;
        }
        // A fence still open at the end (a streaming answer) is code to the end.
        if (info.isEmpty() && looksLikeShell(lines.mid(index + 1, end - index - 1))) {
            lines[index] = fence.captured(1) + marker + QStringLiteral("shell");
            changed = true;
        }
        index = end;
    }
    return changed ? lines.join(u'\n') : markdown;
}
} // namespace faifocode
