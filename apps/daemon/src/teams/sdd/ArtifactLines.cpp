#include "teams/sdd/ArtifactReader.h"

#include <QStringDecoder>

namespace faifocode::daemon::teams::sdd::detail {

void report(Artifacts& result, const Source& source, const QString& message) {
    if (result.diagnostics.size() < maximumDiagnostics - 1)
        result.diagnostics.append({source, message});
    else if (result.diagnostics.size() == maximumDiagnostics - 1)
        result.diagnostics.append({source, QStringLiteral("Further diagnostics omitted.")});
}

QRegularExpressionMatch match(const QString& pattern, const QString& text) {
    return QRegularExpression(QRegularExpression::anchoredPattern(pattern)).match(text);
}

bool validId(const QString& text) {
    static const QRegularExpression pattern(QRegularExpression::anchoredPattern(idPattern));
    return text.size() <= 64 && pattern.match(text).hasMatch();
}

bool hasMarker(const QString& text) {
    static const QRegularExpression marker(QStringLiteral("<!--\\s*sdd\\b"),
                                           QRegularExpression::CaseInsensitiveOption);
    return text.contains(marker);
}

bool readLines(const Entry& entry, Lines& lines, Artifacts& result, LineMode mode) {
    if (entry.bytes.size() > maximumBlobBytes) {
        report(result, {entry.path}, QStringLiteral("Reduce the file to at most 128 KiB."));
        return false;
    }
    QStringDecoder utf8(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    const QString decoded = utf8(entry.bytes);
    if (utf8.hasError() || decoded.contains(QChar::Null) ||
        entry.bytes.startsWith("\xef\xbb\xbf")) {
        report(result, {entry.path}, QStringLiteral("Save as UTF-8 without BOM or NUL bytes."));
        return false;
    }

    QChar fence;
    qsizetype fenceLength = 0;
    bool comment = false;
    Source opening;
    qsizetype offset = 0;
    qsizetype number = 0;
    const auto commentStart = QStringLiteral("<!--");
    const auto commentEnd = QStringLiteral("-->");
    static const QRegularExpression fencePattern(QStringLiteral("^ {0,3}(`{3,}|~{3,})(.*)$"));
    while (offset < entry.bytes.size()) {
        const auto newline = entry.bytes.indexOf('\n', offset);
        const auto end = newline < 0 ? entry.bytes.size() : newline;
        const auto raw = QByteArrayView(entry.bytes).sliced(offset, end - offset);
        const Source source{entry.path, ++number, offset, raw.size()};
        offset = end + 1;
        if (number > maximumLines || raw.size() > maximumLineBytes) {
            report(result, source,
                   QStringLiteral("Limit files to 4096 lines and lines to 4096 bytes."));
            return false;
        }
        auto logical = raw;
        if (newline >= 0 && logical.endsWith('\r'))
            logical.chop(1);
        if (logical.contains('\r')) {
            report(result, source, QStringLiteral("Use LF or CRLF line endings."));
            return false;
        }
        QString text = QString::fromUtf8(logical);
        if (mode == LineMode::Text) {
            if (!text.trimmed().isEmpty())
                lines.append({text, source});
            continue;
        }
        if (comment) {
            const auto close = text.indexOf(commentEnd);
            const auto nested = text.indexOf(commentStart);
            if (nested >= 0 && (close < 0 || nested < close)) {
                report(result, source,
                       QStringLiteral("Use separate HTML comments without nesting."));
                return false;
            }
            if (close >= 0) {
                if (!text.sliced(close + 3).trimmed().isEmpty()) {
                    report(result, source,
                           QStringLiteral("Close a multiline comment on its own line."));
                    return false;
                }
                comment = false;
            }
            continue;
        }
        const auto delimiter = fencePattern.match(text);
        if (!fence.isNull()) {
            if (delimiter.hasMatch() && delimiter.capturedView(1).front() == fence &&
                delimiter.capturedLength(1) >= fenceLength &&
                delimiter.capturedView(2).trimmed().isEmpty())
                fence = {};
            continue;
        }
        if (delimiter.hasMatch()) {
            fence = delimiter.capturedView(1).front();
            if (fence == u'`' && delimiter.capturedView(2).contains(u'`')) {
                report(result, source,
                       QStringLiteral("Remove backticks from the fence info string."));
                return false;
            }
            fenceLength = delimiter.capturedLength(1);
            opening = source;
            continue;
        }

        static const QRegularExpression ambiguousBlock(
            QStringLiteral(R"(^ {0,3}(?:<(?!!--)[!/?A-Za-z]|={2,}[ \t]*$))"));
        if (text.contains(ambiguousBlock)) {
            report(result, source,
                   QStringLiteral("Use ATX headings and plain Markdown outside code fences."));
            return false;
        }

        const auto start = text.indexOf(commentStart);
        if (start >= 0) {
            if (text.indexOf(commentStart, start + commentStart.size()) >= 0) {
                report(result, source, QStringLiteral("Use one HTML comment opening per line."));
                return false;
            }
            const auto close = text.indexOf(commentEnd, start + commentStart.size());
            const bool endsLine =
                close >= 0 && text.sliced(close + commentEnd.size()).trimmed().isEmpty();
            static const QRegularExpression teamMarker(QStringLiteral(R"(<!--\s*team\b)"),
                                                       QRegularExpression::CaseInsensitiveOption);
            if (mode == LineMode::OpenSpec ? hasMarker(text) : text.contains(teamMarker)) {
                if (!endsLine) {
                    report(result, source,
                           QStringLiteral("Use one complete SDD marker at the end of the line."));
                    return false;
                }
            } else {
                const bool standalone = text.first(start).trimmed().isEmpty();
                if (close < 0 && !standalone) {
                    report(result, source,
                           QStringLiteral("Put a multiline comment on separate lines."));
                    return false;
                }
                if (standalone && (close < 0 || endsLine)) {
                    comment = close < 0;
                    opening = source;
                    continue;
                }
                if (mode == LineMode::SpecKit && close >= 0)
                    text.replace(start, close + commentEnd.size() - start, u' ');
            }
        }
        if (!text.trimmed().isEmpty())
            lines.append({text, source});
    }
    if (comment || !fence.isNull()) {
        report(result, opening, QStringLiteral("Close the Markdown comment or code fence."));
        return false;
    }
    return true;
}

} // namespace faifocode::daemon::teams::sdd::detail
