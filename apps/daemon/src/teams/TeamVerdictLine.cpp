#include "teams/TeamVerdictLine.h"
#include "teams/Team.h"

#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace faifocode::daemon::teams::verdict_line {

Severities count(const QString& reply) {
    Severities found;
    const auto add = [&found](const QString& level) {
        switch (level.at(0).toUpper().unicode()) {
        case 'C':
        case 'H':
            ++found.high;
            break;
        case 'M':
            ++found.medium;
            break;
        case 'L':
            ++found.low;
            break;
        case 'N':
            ++found.nit;
            break;
        default:
            break;
        }
    };
    constexpr auto insensitive = QRegularExpression::CaseInsensitiveOption;
    // A line may start with a list mark, a quote, emphasis, or the reviewer's mark that a
    // finding is fixed (✅) or still open (❌). A finding's id, then its severity:
    // "- **H1, High.** `a.cpp:3`", "- **L1 (Low), a.cpp:9:**", "**M1 — Medium — a.cpp:1:**",
    // "- N2: Nit", "[L3] low".
    static const QRegularExpression withId(
        QStringLiteral(R"(^([\s>*_\-•+✅❌]*)[*_\[]*([A-Z]{1,2}\d{1,3})[*_\]]*\s*)"
                       R"((?:[—–\-:,(]\s*)?[*_]*\s*(critical|high|medium|low|nit)\b(.*)$)"),
        insensitive);
    // A finding without an id that starts with its severity: "- **Low**, `a.cpp:4`: …",
    // "High: …", "Nit — …". A count after it ("- High: 0") is a summary, not a finding.
    static const QRegularExpression leading(
        QStringLiteral(R"(^([\s>*_\-•+✅❌]*)(critical|high|medium|low|nit)\b[*_]*)"
                       R"((?:\s*[,.:;(]|\s+[—–\-]|\s*$)(?!\s*\d)(.*)$)"),
        insensitive);
    // "- **High**: none.", "- Low: không có.": a severity with nothing under it.
    static const QRegularExpression nothing(
        QStringLiteral(R"(^[\s*_:.,;—–\-]*(?:none|no findings|n/a|không có|không)[\s.!*_]*$)"),
        insensitive);
    // A finding that names its severity before a colon: "web/cart.ts:4 high: no total." A
    // count after the colon ("High: 0, Medium: 1") is a summary, not a finding.
    static const QRegularExpression named(
        QStringLiteral(R"(\b(critical|high|medium|low|nit)\b\s*:(?!\s*\d)(.*)$)"), insensitive);
    // Round 2 lists the earlier findings again with what became of them: "L1 — Low — fixed",
    // "- **L1 (Low), …:** ✅ **đã sửa.**". ✅ or "đã sửa" anywhere on the line settles it;
    // "fixed" does when it reads as the mark, not as prose: at the end, or before "in",
    // punctuation or a dash ("fixed in abc12", "— fixed."), so "fixed findings count" and
    // "fixed-width" stay open. A line also marked open (❌) is open.
    static const QRegularExpression settled(
        QStringLiteral(R"(✅|đã sửa|\b(?:fixed|resolved|addressed)\b)"
                       R"((?=[\s.!*_)]*(?:$|\b(?:in|at|by|on)\b|\s[—–\-]|[,;:])))"),
        insensitive);
    const auto open = [](const QString& line) {
        return line.contains(QChar(0x274C)) || !settled.match(line).hasMatch();
    };
    const QStringList lines = reply.split(QLatin1Char('\n'));
    QSet<QString> seen;
    for (const QString& line : lines) {
        if (line.trimmed().startsWith(QStringLiteral("Verdict"), Qt::CaseInsensitive))
            continue;
        if (const auto match = withId.match(line); match.hasMatch()) {
            // Each id once: a finding referred to again later is not counted twice.
            const QString id = match.captured(2).toUpper();
            if (seen.contains(id))
                continue;
            seen.insert(id);
            if (open(line))
                add(match.captured(3));
        } else if (const auto first = leading.match(line);
                   first.hasMatch() && !nothing.match(first.captured(3)).hasMatch()) {
            seen.insert(QString());
            if (open(line))
                add(first.captured(2));
        }
    }
    if (!seen.isEmpty()) {
        found.stated = true;
        return found;
    }
    for (const QString& line : lines) {
        if (line.trimmed().startsWith(QStringLiteral("Verdict"), Qt::CaseInsensitive))
            continue;
        const auto match = named.match(line);
        if (!match.hasMatch())
            continue;
        found.stated = true;
        if (open(line))
            add(match.captured(1));
    }
    return found;
}

QString counts(const Severities& severities, const QString& language) {
    if (!severities.stated)
        return say(language, QT_TRANSLATE_NOOP("Team", "severity not stated"));
    return say(language, QT_TRANSLATE_NOOP("Team", "%1 High, %2 Medium, %3 Low, %4 Nit"))
        .arg(severities.high)
        .arg(severities.medium)
        .arg(severities.low)
        .arg(severities.nit);
}

QString text(const Verdict& verdict) {
    QString line =
        say(verdict.language, QT_TRANSLATE_NOOP("Team", "Verdict on %1")).arg(verdict.taskId);
    if (!verdict.pullRequest.isEmpty())
        line +=
            say(verdict.language, QT_TRANSLATE_NOOP("Team", " (PR %1)")).arg(verdict.pullRequest);
    // Limit 0: the pass has no limit.
    if (verdict.limit == 0)
        line += say(verdict.language, QT_TRANSLATE_NOOP("Team", ", round %1 by %2: "))
                    .arg(verdict.round)
                    .arg(verdict.reviewer);
    else
        line += say(verdict.language, QT_TRANSLATE_NOOP("Team", ", round %1 of %2 by %3: "))
                    .arg(verdict.round)
                    .arg(verdict.limit)
                    .arg(verdict.reviewer);
    if (!verdict.findings)
        return line +
               say(verdict.language, QT_TRANSLATE_NOOP("Team", "no findings. Ready to merge."));
    line += say(verdict.language, QT_TRANSLATE_NOOP("Team", "findings (%1)."))
                .arg(counts(count(verdict.reply), verdict.language));
    if (verdict.ready)
        return line + say(verdict.language,
                          QT_TRANSLATE_NOOP("Team", " None of them blocks: ready to merge."));
    if (verdict.ungraded)
        line += say(verdict.language,
                    QT_TRANSLATE_NOOP("Team",
                                      " The reviewer gave no usable severities, also when asked "
                                      "again, so every finding blocks, minor ones too, and the fix "
                                      "needs another review."));
    if (verdict.unknownCommit)
        line +=
            say(verdict.language,
                QT_TRANSLATE_NOOP("Team", " The task names no full commit, so severities cannot be "
                                          "used: every finding blocks, minor ones too, and the fix "
                                          "needs another review."));
    if (verdict.developerCloses)
        return line +
               say(verdict.language,
                   QT_TRANSLATE_NOOP("Team", " All are p2 or nit: back to its developer, whose fix "
                                             "on a new commit makes it ready without another "
                                             "review."));
    line += verdict.atLimit
                ? say(verdict.language,
                      QT_TRANSLATE_NOOP("Team", " The round limit is reached: you decide."))
                : say(verdict.language,
                      QT_TRANSLATE_NOOP("Team",
                                        " Back to its developer; decide on any finding outside the "
                                        "task's scope."));
    return line;
}

} // namespace faifocode::daemon::teams::verdict_line
