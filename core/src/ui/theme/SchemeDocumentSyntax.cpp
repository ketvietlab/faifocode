#include "ui/theme/SchemeDocumentSyntax.h"
#include "FaifoSyntax.h"
#include <QTextBlock>
#include <QTextDocument>
namespace faifocode {
namespace {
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
                format.setFontWeight(QFont::Bold);
            if (style.italic.value_or(false))
                format.setFontItalic(true);
            if (style.underline.value_or(false))
                format.setFontUnderline(true);
            setFormat(int(span.start), int(span.length), format);
        }
        setCurrentBlockState(state);
    }

  private:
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
} // namespace faifocode
