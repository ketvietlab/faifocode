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

Grave grave(const QString& review) {
    constexpr auto options =
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;
    // One severity as reviewers write it, marks included, or a list of them ("P0/P1").
    const QString marks = QStringLiteral(R"([*_`(\[\])]*)");
    const QString one =
        marks + QStringLiteral("(?:p[0-3]|critical|high|medium|low|nit|blockers?|unknown)") + marks;
    const QString listed =
        one + QStringLiteral(R"((?:\s*(?:[,/&–\-]|\b(?:and|or|nor|và|hoặc|hay)\b)+\s*)") + one +
        QStringLiteral(")*");
    // "No P0 or P1", "không còn lỗi High", "0 Critical": the severities named have no finding.
    static const QRegularExpression denied(
        QStringLiteral(
            R"((?<![\w.:#])(?:no|zero|without|0|not(?:\s+an?)?|không(?:\s+(?:có|còn|phải))*)\s+)"
            R"((?:(?:any|open|new|remaining|other|further|blocking|findings?|lỗi|là|còn|thấy|phát hiện)\s+)*)") +
            listed + QStringLiteral(R"((?![\w]))"),
        options);
    // "High: 0", "| Critical | 0 |", "P0/P1: none": a count of nothing, up to the next one.
    static const QRegularExpression empty(
        QStringLiteral(R"((?<!\w))") + listed +
            QStringLiteral(R"(\s*[:=|]?\s*[*_`]*(?:0|none|n/a|không có|không)[*_`]*)"
                           R"((?=[\s.)|*_]*(?:$|[,;·|/(\-–—]\s*)") +
            one + QStringLiteral("))"),
        options);
    // "2 High" and "High: 2": a summary of counts.
    static const QRegularExpression summary(
        QStringLiteral(R"((?<![\w.:#])(\d{1,2})\s+[*_`]*(?:p[01]|critical|high|blockers?)(?!\w)|)"
                       R"((?<!\w)(?:p[01]|critical|high|blockers?)[*_`]*\s*[:=|]\s*[*_`]*(\d{1,2}))"
                       R"((?=[\s.)|*_]*(?:$|[,;·|/])))"),
        options);
    static const QRegularExpression graded(QStringLiteral(R"((?<!\w)(?:p|sev[\s\-]?)[01](?!\w))"),
                                           options);
    // "Mức nghiêm trọng" names the scale, not a severity.
    static const QRegularExpression worded(
        QStringLiteral(
            R"((?<!\w)(?:critical|high(?!-level)|blockers?|(?<!mức )(?<!độ )(?<!không )nghiêm trọng)(?!\w))"),
        options);
    // Words of ordinary prose too: a severity only where one is stated.
    static const QRegularExpression labelled(
        QStringLiteral(
            R"((?:^[\s>*_\-•+❌\d.)]*|[\[(|·—–]\s*[*_`]*|(?:severity|mức(?:\s+độ)?|nghiêm trọng)["']?\s*[:=]?\s*["'*_`]*))"
            R"((?:unknown|cao)(?=["'*_`]*\s*(?:$|[\])|:·—–,;.}])))"),
        options);
    static const QRegularExpression id(
        QStringLiteral(R"((?<!\w)(?!P[0-3](?!\d))[A-Z]{1,2}\d{1,3}(?!\w))"));
    // Settled at the end of the line, or marked so: "— fixed in abc12.", "✅ **đã sửa.**".
    static const QRegularExpression closed(
        QStringLiteral(R"((?:[—–\-:,;(·|✅]\s*[*_✅\s]*(?:đã sửa|fixed|resolved|addressed)[*_]*)"
                       R"((?:\s+(?:in|at|by|ở|tại)\s+[`\w./\-]+)?[\s.!*_)|✅]*$)|)"
                       R"((?:✅\s*[*_]*(?:đã sửa|fixed|resolved|addressed)))"),
        options);
    static const QRegularExpression reopened(
        QStringLiteral(R"(❌|(?<!\w)(?:not|still|but|however|again|chưa|vẫn|nhưng)(?!\w))"),
        options);
    static const QRegularExpression rule(QStringLiteral(R"(mandatory_rule\W{1,5}true\b)"), options);
    static const QRegularExpression stated(
        QStringLiteral(R"(["']?severity["']?\s*[:=]\s*["'](?:p0|p1|unknown|high|critical)["'])"),
        options);

    qsizetype lines = 0;
    qsizetype summed = 0;
    QSet<QString> seen;
    const QStringList all = review.split(QLatin1Char('\n'));
    for (const QString& whole : all) {
        if (whole.trimmed().startsWith(QStringLiteral("Verdict"), Qt::CaseInsensitive))
            continue;
        if (closed.match(whole).hasMatch() && !reopened.match(whole).hasMatch())
            continue;
        QString line = whole;
        line.remove(empty);
        line.remove(denied);
        qsizetype counted = 0;
        for (auto it = summary.globalMatch(line); it.hasNext();) {
            const auto match = it.next();
            counted += (match.hasCaptured(1) ? match.captured(1) : match.captured(2)).toInt();
        }
        summed = std::max(summed, counted);
        line.remove(summary);
        const qsizetype here =
            std::max({line.count(graded), line.count(worded), line.count(labelled)});
        if (here == 0)
            continue;
        // A finding with an id is one, however often it is mentioned.
        if (const auto named = id.match(line); named.hasMatch()) {
            if (seen.contains(named.captured()))
                continue;
            seen.insert(named.captured());
        }
        lines += here;
    }
    const qsizetype serious =
        std::max({lines, summed, review.count(stated), qsizetype(count(review).high)});
    return {.serious = int(serious), .mandatory = int(review.count(rule))};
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
