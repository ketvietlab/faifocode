#include "VsCodeImport_p.h"
#include "VsCodeMapping.h"
#include <QSet>
#include <array>
#include <iterator>

namespace faifocode::vscode_detail {
namespace {
bool supportedAtom(const QString& scope) {
    if (scope.isEmpty())
        return false;
    for (const auto c : scope) {
        if (!((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9') ||
              c == u'.' || c == u'-' || c == u'_'))
            return false;
    }
    return true;
}
// How specific a selector atom is for a scope: its number of dotted parts when it is the
// scope or a dotted prefix of it, otherwise zero.
int specificity(const QString& atom, const QString& scope) {
    if (scope != atom && !scope.startsWith(atom + u'.'))
        return 0;
    return int(atom.count(u'.')) + 1;
}
struct Candidate {
    int specificity = 0;
    qsizetype order = -1;
    QJsonValue value;
    QString source;
};
// TextMate ranking: the more specific selector wins, and a later rule wins a tie.
void consider(Candidate& best, int specificity, qsizetype order, const QJsonValue& value,
              const QString& source) {
    if (specificity > best.specificity ||
        (specificity == best.specificity && specificity > 0 && order > best.order))
        best = {specificity, order, value, source};
}
void applyFontStyle(const QJsonValue& font, SyntaxStyle& style, ImportReport& out,
                    const QString& source) {
    if (!font.isString()) {
        report(out, ImportDisposition::Skipped, source + QStringLiteral("/fontStyle"), {},
               QStringLiteral("fontStyle must be a string; flags left unset"));
        return;
    }
    style.bold = false;
    style.italic = false;
    style.underline = false;
    auto text = font.toString();
    for (auto& c : text)
        if (c.isSpace())
            c = u' ';
    for (const auto& flag : text.split(' ', Qt::SkipEmptyParts)) {
        if (flag == u"bold")
            style.bold = true;
        else if (flag == u"italic")
            style.italic = true;
        else if (flag == u"underline")
            style.underline = true;
        else
            report(out, ImportDisposition::Skipped, source + QStringLiteral("/fontStyle/") + flag,
                   {}, QStringLiteral("Unsupported font effect (including strikethrough) omitted"));
    }
}
} // namespace
void mapGlobalColors(const QList<Rule>& rules, AuthoredColors& colors,
                     const QSet<QString>& declared, ImportReport& out) {
    const QMap<QString, QString> aliases{
        {"foreground", "editor.foreground"},
        {"background", "editor.background"},
        {"caret", "editorCursor.foreground"},
        {"selection", "editor.selectionBackground"},
        {"lineHighlight", "editor.lineHighlightBackground"},
        {"gutterForeground", "editorLineNumber.foreground"},
        {"invisibles", "editorWhitespace.foreground"},
        {"guide", "editorIndentGuide.background"},
        {"inactiveSelection", "editor.inactiveSelectionBackground"}};
    const QStringList ansi{
        "ansiBlack",       "ansiRed",           "ansiGreen",       "ansiYellow",
        "ansiBlue",        "ansiMagenta",       "ansiCyan",        "ansiWhite",
        "ansiBrightBlack", "ansiBrightRed",     "ansiBrightGreen", "ansiBrightYellow",
        "ansiBrightBlue",  "ansiBrightMagenta", "ansiBrightCyan",  "ansiBrightWhite"};
    for (const auto& rule : rules) {
        const auto scope = rule.value.value(QStringLiteral("scope"));
        if (!scope.isUndefined() && !(scope.isString() && scope.toString().trimmed().isEmpty()))
            continue;
        const auto settings = rule.value.value(QStringLiteral("settings")).toObject();
        for (auto it = settings.begin(); it != settings.end(); ++it) {
            const auto source = rule.source + '/' + it.key();
            const auto id = ansi.contains(it.key()) ? QStringLiteral("terminal.") + it.key()
                                                    : aliases.value(it.key());
            if (id.isEmpty()) {
                report(out, ImportDisposition::Skipped, source, {},
                       it.key() == u"fontStyle"
                           ? QStringLiteral(
                                 "Global token typography has no shared default-text style slot")
                           : QStringLiteral(
                                 "Global TextMate setting has no supported color conversion"));
                continue;
            }
            const auto parsed = parseColor(it.value());
            if (!parsed || declared.contains(id)) {
                report(out, ImportDisposition::Skipped, source, id,
                       !parsed ? QStringLiteral("Invalid global TextMate color")
                               : QStringLiteral(
                                     "Explicit workbench color declaration takes precedence"));
                continue;
            }
            colors[id] = {*parsed, source};
            report(out, ImportDisposition::Approximated, source, id,
                   QStringLiteral(
                       "Global TextMate color converted before workbench fallback resolution"));
        }
    }
}
void mapRules(const QList<Rule>& rules, ColorScheme& scheme, ImportReport& out) {
    constexpr auto roleCount = std::size(roleScopes);
    std::array<Candidate, roleCount> foreground, fontStyle;
    for (qsizetype order = 0; order < rules.size(); ++order) {
        const auto& rule = rules[order];
        const auto rawSettings = rule.value.value(QStringLiteral("settings"));
        if (!rawSettings.isObject()) {
            report(out, ImportDisposition::Skipped, rule.source, {},
                   QStringLiteral("Token rule settings must be an object"));
            continue;
        }
        const auto settings = rawSettings.toObject();
        const auto selector = rule.value.value(QStringLiteral("scope"));
        if (selector.isUndefined() ||
            (selector.isString() && selector.toString().trimmed().isEmpty()))
            continue;
        QStringList selectors;
        if (selector.isString())
            selectors = selector.toString().split(',');
        else if (selector.isArray()) {
            for (const auto& value : selector.toArray()) {
                if (value.isString())
                    selectors.append(value.toString().split(','));
                else
                    report(out, ImportDisposition::Skipped, rule.source + QStringLiteral("/scope"),
                           {}, QStringLiteral("Scope array member must be a string"));
            }
        } else {
            report(out, ImportDisposition::Skipped, rule.source + QStringLiteral("/scope"), {},
                   QStringLiteral("Scope must be a string or array"));
            continue;
        }
        bool used = false;
        for (const auto& raw : selectors) {
            const auto atom = raw.trimmed();
            const auto source = rule.source + QStringLiteral("/scope/") + atom;
            if (!supportedAtom(atom)) {
                report(out, ImportDisposition::Skipped, source, {},
                       QStringLiteral("Unsupported selector; only single dotted scopes are "
                                      "matched, without a scope stack"));
                continue;
            }
            bool matched = false;
            for (std::size_t role = 0; role < roleCount; ++role) {
                const int rank = specificity(atom, QString::fromLatin1(roleScopes[role].scope));
                if (rank == 0)
                    continue;
                matched = true;
                if (settings.contains(QStringLiteral("foreground")))
                    consider(foreground[role], rank, order,
                             settings.value(QStringLiteral("foreground")), rule.source);
                if (settings.contains(QStringLiteral("fontStyle")))
                    consider(fontStyle[role], rank, order,
                             settings.value(QStringLiteral("fontStyle")), rule.source);
            }
            if (!matched)
                report(out, ImportDisposition::Skipped, source, {},
                       QStringLiteral("No shared role's representative scope matches"));
            used = used || matched;
        }
        if (used)
            for (auto it = settings.begin(); it != settings.end(); ++it)
                if (it.key() != u"foreground" && it.key() != u"fontStyle")
                    report(out, ImportDisposition::Skipped, rule.source + '/' + it.key(), {},
                           QStringLiteral(
                               "Syntax background or setting has no shared-role equivalent"));
    }
    const auto defaultForeground = scheme.editor.value(QStringLiteral("fg"));
    for (std::size_t role = 0; role < roleCount; ++role) {
        const QString name = QString::fromLatin1(roleScopes[role].role);
        const QString target = QStringLiteral("syntax.") + name;
        const QString scope = QString::fromLatin1(roleScopes[role].scope);
        SyntaxStyle style;
        if (const auto& best = foreground[role]; best.specificity > 0) {
            if (const auto fg = parseColor(best.value)) {
                style.fg = *fg;
                report(out, ImportDisposition::Approximated, best.source, target,
                       QStringLiteral("Most specific rule for ") + scope +
                           QStringLiteral("; later rules win ties"));
            } else
                report(out, ImportDisposition::Skipped, best.source + QStringLiteral("/foreground"),
                       target, QStringLiteral("Invalid syntax foreground; role left unset"));
        } else if (defaultForeground.isValid()) {
            // VS Code draws a token no rule colours in the editor foreground.
            style.fg = defaultForeground;
            report(out, ImportDisposition::Approximated, QStringLiteral("editor.fg"), target,
                   QStringLiteral("No rule colours ") + scope +
                       QStringLiteral("; editor foreground used"));
        }
        if (const auto& best = fontStyle[role]; best.specificity > 0)
            applyFontStyle(best.value, style, out, best.source);
        else
            style.bold = style.italic = style.underline = false;
        scheme.syntax.insert(name, style);
    }
}
} // namespace faifocode::vscode_detail
