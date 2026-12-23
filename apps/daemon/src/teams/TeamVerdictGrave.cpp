// What a review says against skipping another review (ADR 0132). Reviewers write severities in
// many ways, so this reads for the reasons to keep a finding blocking and lets go only of what
// is plainly none: anything it cannot place counts.
#include "teams/TeamVerdictLine.h"

#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace faifocode::daemon::teams::verdict_line {
namespace {

constexpr auto options =
    QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption;

// The review without its Markdown emphasis, so "_P1_", "__P0__", "**P1**" and "`P1`" all read
// "P1". An underscore inside a word ("mandatory_rule", "high_water_mark") is part of it.
QString plain(const QString& review) {
    static const QRegularExpression invisible(QStringLiteral(R"([\p{Cf}\x{FE0F}])"), options);
    static const QRegularExpression emphasis(
        QStringLiteral(R"([*`~]+|(?<![\p{L}\p{N}])_+|_+(?![\p{L}\p{N}]))"), options);
    QString text = review.normalized(QString::NormalizationForm_KC);
    text.remove(invisible);
    text.replace(emphasis, QStringLiteral(" "));
    return text;
}

// "unknown" and "cao" (high) are words of ordinary prose too. They are one only between two
// other words ("the unknown column"), or before a word on a line whose finding already has a minor
// severity ("Low: unknown keys are dropped"). Anywhere else they state a severity.
qsizetype labels(const QString& line) {
    static const QRegularExpression label(
        QStringLiteral(R"((?<![\p{L}\p{N}])(?:unknown|cao)(?![\p{L}\p{N}]))"), options);
    static const QRegularExpression scaleBefore(
        QStringLiteral(R"((?:severity|priority|mức|độ|trọng)[^\p{L}\p{N}]*$)"), options);
    static const QRegularExpression scaleAfter(
        QStringLiteral(R"(^[^\p{L}\p{N}]*(?:severity|priority|mức|độ))"), options);
    static const QRegularExpression wordBefore(QStringLiteral(R"((?<![\p{L}\p{N}])\p{L}+\s+$)"),
                                               options);
    static const QRegularExpression wordAfter(QStringLiteral(R"(^(?:\s+|-)\p{L})"), options);
    static const QRegularExpression minorBefore(
        QStringLiteral(R"((?<![\p{L}\p{N}])(?:p[23]|medium|low|nit)(?![\p{L}\p{N}]))"
                       R"((?!.*(?<![\p{L}\p{N}])\p{L}{1,2}\d{1,3}(?![\p{L}\p{N}])))"),
        options);
    qsizetype found = 0;
    for (auto it = label.globalMatch(line); it.hasNext();) {
        const auto match = it.next();
        const QString before = line.left(match.capturedStart());
        const QString after = line.mid(match.capturedEnd());
        const bool scale =
            scaleBefore.match(before).hasMatch() || scaleAfter.match(after).hasMatch();
        const bool prose =
            wordAfter.match(after).hasMatch() &&
            (wordBefore.match(before).hasMatch() || minorBefore.match(before).hasMatch());
        if (scale || !prose)
            ++found;
    }
    return found;
}

// A rule counts unless its value is plainly false, whatever stands between the two. Each JSON
// field is one; prose cannot be counted, so any mention of a mandatory rule there is one.
qsizetype mandatoryRules(QString text) {
    const QString name = QStringLiteral(
        R"((?:mandatory[\s_\-]*rules?+|(?:quy tắc|quy định|luật)\s+bắt buộc)(?![\p{L}\p{N}]))");
    const QString unset =
        QStringLiteral(R"((?!\s*[:=|]?\s*["']?(?:false|none|no|không)(?![\p{L}\p{N}])))");
    static const QRegularExpression denied(
        QStringLiteral(R"((?<![\p{L}\p{N}])(?:no|zero|without|0|not(?:\s+an?)?|)"
                       R"(không(?:\s+(?:có|phải|là|vi phạm))*)\s+)") +
            name,
        options);
    static const QRegularExpression field(
        QStringLiteral(R"(["']mandatory[\s_\-]*rules?+\s*+["'])") + unset, options);
    static const QRegularExpression mention(QStringLiteral(R"((?<![\p{L}\p{N}]))") + name +
                                                QStringLiteral(R"(\s*+["']?+)") + unset,
                                            options);
    text.remove(denied);
    return std::max(text.count(field), qsizetype(text.contains(mention) ? 1 : 0));
}

} // namespace

Grave grave(const QString& review) {
    // One severity as reviewers write it, or a list of them ("P0/P1").
    const QString one = QStringLiteral(
        R"([(\[\])]*(?:p[0-3]|critical|high|medium|low|nit|blockers?|unknown)[(\[\])]*)");
    const QString joined =
        QStringLiteral(R"((?:[–\-]|\s*(?:[/&]|\b(?:and|or|nor|và|hoặc|hay)\b)+\s*))");
    const QString listed = one + QStringLiteral("(?:(?:") + joined +
                           QStringLiteral(R"(|\s*,\s*))") + one + QStringLiteral(")*");
    // "No P0 or P1", "không còn lỗi High", "0 Critical": the severities named have no finding.
    // After a comma, one that goes on to say something is its own: "No P0, P1: loses money."
    static const QRegularExpression denied(
        QStringLiteral(
            R"((?<![\w.:#])(?:no|zero|without|0|not(?:\s+an?)?|không(?:\s+(?:có|còn|phải))*)\s+)"
            R"((?:(?:any|open|new|remaining|other|further|blocking|findings?|lỗi|là|còn|thấy|phát hiện)\s+)*)") +
            one + QStringLiteral("(?:") + joined + one +
            QStringLiteral(R"(|\s*,\s*(?:(?:and|or|nor|và|hoặc|hay)\s+)?)") + one +
            QStringLiteral(R"((?!\w)(?!\s*[:—–\-]\s*[^\s\d]))*(?!\w))"),
        options);
    // "High: 0", "| Critical | 0 |", "P0/P1: none": a count of nothing, up to the next one.
    static const QRegularExpression empty(
        QStringLiteral(R"((?<!\w))") + listed +
            QStringLiteral(R"(\s*[:=|]?\s*(?:0|none|n/a|không có|không))"
                           R"((?=[\s.)|]*(?:$|[,;·|/(\-–—]\s*)") +
            one + QStringLiteral("))"),
        options);
    // "2 High" and "High: 2": a summary of counts.
    static const QRegularExpression summary(
        QStringLiteral(R"((?<![\w.:#])(\d{1,2})\s+(?:p[01]|critical|high|blockers?)(?!\w)|)"
                       R"((?<!\w)(?:p[01]|critical|high|blockers?)\s*[:=|]\s*(\d{1,2}))"
                       R"((?=[\s.)|]*(?:$|[,;·|/])))"),
        options);
    // "P1", "P-1", "Sev 1", "Severity: 1", "priority 0"; an underscore beside it is no letter.
    static const QRegularExpression graded(
        QStringLiteral(R"((?<![\p{L}\p{N}])(?:p[\s\-]?|(?:sev|severity|priority)[\s\-:]*)[01])"
                       R"((?![\p{L}\p{N}])(?!\s+(?:p[23]|medium|low|nit)(?!\w)))"),
        options);
    // "Mức nghiêm trọng" names the scale, not a severity.
    static const QRegularExpression worded(
        QStringLiteral(
            R"((?<!\w)(?:critical|high(?!-level)|blockers?|(?<!mức )(?<!độ )(?<!không )nghiêm trọng)(?!\w))"),
        options);
    static const QRegularExpression id(
        QStringLiteral(R"((?<!\w)(?!P[0-3](?!\d))[A-Z]{1,2}\d{1,3}(?!\w))"));
    // Settled at the end of the line, or marked so: "— fixed in abc12.", "✅ đã sửa."
    static const QRegularExpression closed(
        QStringLiteral(R"((?:[—–\-:,;(·|✅]\s*[✅\s]*(?:đã sửa|fixed|resolved|addressed))"
                       R"((?:\s+(?:in|at|by|ở|tại)\s+(?=\S*\d)[\w./\-]+)?[\s.!)|✅]*$)|)"
                       R"((?:✅\s*(?:đã sửa|fixed|resolved|addressed)(?!\w)))"),
        options);
    static const QRegularExpression reopened(
        QStringLiteral(R"(❌|(?<!\w)(?:not|still|but|however|again|remain\w*|partly|partially|)"
                       R"(chưa|vẫn|còn|nhưng|một phần)(?!\w))"),
        options);
    // The value of a JSON severity counts unless it is a minor one, wherever the value stands.
    static const QRegularExpression stated(
        QStringLiteral(R"(["']severity["'](?=\s*[:=])(?!\s*[:=]\s*["']\s*(?:p2|nit)\s*["']))"),
        options);

    const QString text = plain(review);
    qsizetype lines = 0;
    qsizetype summed = 0;
    QSet<QString> seen;
    const QStringList all = text.split(QLatin1Char('\n'));
    for (const QString& whole : all) {
        QString line = whole;
        // What follows the mark of a settled finding is read like any other line.
        if (const auto settled = closed.match(whole);
            settled.hasMatch() && !reopened.match(whole).hasMatch())
            line = whole.mid(settled.capturedEnd());
        line.remove(empty);
        line.remove(denied);
        qsizetype counted = 0;
        for (auto it = summary.globalMatch(line); it.hasNext();) {
            const auto match = it.next();
            counted += (match.hasCaptured(1) ? match.captured(1) : match.captured(2)).toInt();
        }
        summed = std::max(summed, counted);
        line.remove(summary);
        const qsizetype here = std::max({line.count(graded), line.count(worded), labels(line)});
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
        std::max({lines, summed, text.count(stated), qsizetype(count(review).high)});
    return {.serious = int(serious), .mandatory = int(mandatoryRules(text))};
}

} // namespace faifocode::daemon::teams::verdict_line
