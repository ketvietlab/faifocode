#pragma once
#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <algorithm>

// QtCore-only redaction shared by persisted retention excerpts and transcript presentation.
#ifndef Q_MOC_RUN
namespace faifocode {
class TranscriptSanitizer final {
  public:
    [[nodiscard]] static bool isSensitiveKey(const QString& key);
    [[nodiscard]] static QString text(const QString& value);
    [[nodiscard]] static QString url(const QString& value);
    [[nodiscard]] static QJsonValue json(const QJsonValue& value, const QString& key = {});

  private:
    struct Cover {
        qsizetype begin;
        qsizetype end;
        QLatin1StringView mask;
    };
    static void decodeInto(QByteArray& name, char byte);
    static void coverLinks(const QString& value, bool wholeLink, QList<Cover>& covers);
    [[nodiscard]] static QString masked(const QString& value, QList<Cover> covers);
    static void coverRun(QStringView run, qsizetype at, bool wholeLink, QList<Cover>& covers);
    [[nodiscard]] static qsizetype beforeCloser(QStringView run, QChar opener, qsizetype from);
};

inline bool TranscriptSanitizer::isSensitiveKey(const QString& key) {
    static const QSet<QString> exact{QStringLiteral("authorization"),
                                     QStringLiteral("cookie"),
                                     QStringLiteral("credentials"),
                                     QStringLiteral("password"),
                                     QStringLiteral("passwd"),
                                     QStringLiteral("secret"),
                                     QStringLiteral("token"),
                                     QStringLiteral("access_token"),
                                     QStringLiteral("refresh_token"),
                                     QStringLiteral("api_key"),
                                     QStringLiteral("apikey"),
                                     QStringLiteral("client_secret"),
                                     QStringLiteral("auth"),
                                     QStringLiteral("code"),
                                     QStringLiteral("key")};
    const QString normalized = QString(key).toLower().replace('-', '_');
    return exact.contains(normalized) || normalized.endsWith(QStringLiteral("_token")) ||
           normalized.endsWith(QStringLiteral("_password")) ||
           normalized.endsWith(QStringLiteral("_secret")) ||
           normalized.endsWith(QStringLiteral("_api_key"));
}

// Links are masked in place rather than parsed and written back: everything that is not a secret
// stays byte for byte. Where quoting or punctuation leaves the end of a secret open to doubt, the
// mask takes more rather than less.
inline QString TranscriptSanitizer::url(const QString& value) {
    const QUrl parsed(value);
    QList<Cover> covers;
    coverLinks(value, parsed.isValid() && !parsed.scheme().isEmpty(), covers);
    return masked(value, covers);
}

// A closing quote or bracket is given back only when it pairs with the character right before the
// link and nothing but punctuation follows it; otherwise it may be part of the value.
inline qsizetype TranscriptSanitizer::beforeCloser(QStringView run, QChar opener, qsizetype from) {
    static constexpr QLatin1StringView openers("'`([{");
    static constexpr QLatin1StringView closers("'`)]}");
    static constexpr QLatin1StringView trailing("'`)]},;:.!?");
    const qsizetype pair = openers.indexOf(opener);
    if (pair < 0)
        return run.size();
    for (qsizetype i = run.size() - 1; i >= from; --i) {
        if (run[i] == closers[pair])
            return i;
        if (!trailing.contains(run[i]))
            break;
    }
    return run.size();
}

// Adds a byte to a parameter name being decoded. An escape is resolved as soon as it is complete,
// and what comes out of it may complete the one before it, so a name encoded any number of times is
// read in one pass. A "%" that starts no escape stands for itself.
inline void TranscriptSanitizer::decodeInto(QByteArray& name, char byte) {
    const auto isHex = [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    };
    name.append(byte);
    while (name.size() >= 3 && name[name.size() - 3] == '%' && isHex(name[name.size() - 2]) &&
           isHex(name.back())) {
        const char decoded = QByteArray::fromHex(name.last(2)).front();
        name.chop(3);
        name.append(decoded);
    }
}

// A run is text that a link cannot leave: it holds no whitespace, double quote or angle bracket
// unless the whole string is one link. Each "://" in it starts a link of its own.
inline void TranscriptSanitizer::coverRun(QStringView run, qsizetype at, bool wholeLink,
                                          QList<Cover>& covers) {
    static constexpr QLatin1StringView schemeMarks("+.-");
    static constexpr QLatin1StringView authorityEnds("/?#");
    static constexpr QLatin1StringView delimiters("?&#");
    const auto isLetter = [](QChar c) { return c.unicode() < 128 && c.isLetter(); };
    const auto inScheme = [&](QChar c) {
        return isLetter(c) || (c >= u'0' && c <= u'9') || schemeMarks.contains(c);
    };
    const auto encoded = [run](qsizetype i, QLatin1StringView escape) {
        return run[i] == u'%' && run.mid(i, 3).compare(escape, Qt::CaseInsensitive) == 0;
    };

    QList<qsizetype> links;
    qsizetype parameters = wholeLink ? 0 : -1;
    for (qsizetype mark = run.indexOf(QLatin1StringView("://")); mark >= 0;
         mark = run.indexOf(QLatin1StringView("://"), mark + 3)) {
        qsizetype start = mark;
        while (start > 0 && inScheme(run[start - 1]))
            --start;
        while (start < mark && !isLetter(run[start]))
            ++start;
        if (start == mark)
            continue;
        links.append(start);
        const qsizetype authority = mark + 3;
        if (parameters < 0)
            parameters = authority;
        qsizetype lastAt = -1;
        for (qsizetype i = authority; i < run.size() && !authorityEnds.contains(run[i]); ++i) {
            if (run[i] == u'@')
                lastAt = i;
        }
        if (lastAt > authority)
            covers.append({at + authority, at + lastAt, QLatin1StringView("redacted:redacted")});
    }
    if (parameters < 0)
        return;

    bool inQuery = false;
    bool inFragment = false;
    qsizetype next = 0;
    QChar opener;
    for (qsizetype i = parameters; i < run.size(); ++i) {
        inFragment = inFragment || run[i] == u'#';
        inQuery = inQuery || inFragment || run[i] == u'?';
        const qsizetype delimiter = delimiters.contains(run[i])            ? 1
                                    : encoded(i, QLatin1StringView("%26")) ? 3
                                                                           : 0;
        if (!inQuery || delimiter == 0)
            continue;
        // A name may end at "=" or at an encoded one, and may itself contain an encoded one.
        const qsizetype key = i + delimiter;
        qsizetype end = key;
        qsizetype assigns = 0;
        QByteArray name; // run[key, read), decoded
        qsizetype read = key;
        for (; end < run.size() && !delimiters.contains(run[end]) &&
               !encoded(end, QLatin1StringView("%26"));
             ++end) {
            const bool equals = run[end] == u'=';
            if (!equals && !encoded(end, QLatin1StringView("%3d")))
                continue;
            for (const char byte : run.mid(read, end - read).toUtf8())
                decodeInto(name, byte);
            read = end;
            // Every rule for a name is a short word or a suffix, so its tail is enough and a
            // long run of encoded "=" stays linear.
            if (isSensitiveKey(
                    QString::fromUtf8(name.last(std::min<qsizetype>(name.size(), 256))))) {
                assigns = equals ? 1 : 3;
                break;
            }
            if (equals)
                break;
        }
        if (assigns == 0) {
            i = end - 1;
            continue;
        }
        // The value takes any link glued into it. A "#" ends a query, not a fragment.
        const qsizetype begin = end + assigns;
        for (end = begin; end < run.size() && run[end] != u'&' && (inFragment || run[end] != u'#');)
            ++end;
        while (next < links.size() && links[next] < begin) {
            opener = links[next] > 0 ? run[links[next] - 1] : QChar();
            ++next;
        }
        if (end == run.size())
            end = beforeCloser(run, opener, begin);
        if (end > begin)
            covers.append({at + begin, at + end, QLatin1StringView("[redacted]")});
        i = end - 1;
    }
}

inline void TranscriptSanitizer::coverLinks(const QString& value, bool wholeLink,
                                            QList<Cover>& covers) {
    // ASCII whitespace only, as in the other patterns here.
    const auto breaks = [](QChar c) {
        return c == u' ' || (c >= u'\t' && c <= u'\r') || c == u'"' || c == u'<' || c == u'>';
    };
    const QStringView view(value);
    for (qsizetype begin = 0; begin < view.size();) {
        qsizetype end = wholeLink ? view.size() : begin;
        while (end < view.size() && !breaks(view[end]))
            ++end;
        if (end > begin)
            coverRun(view.mid(begin, end - begin), begin, wholeLink, covers);
        begin = end + 1;
    }
}

// Covers may come in any order and overlap; overlapping ones become one.
inline QString TranscriptSanitizer::masked(const QString& value, QList<Cover> covers) {
    if (covers.isEmpty())
        return value;
    std::sort(covers.begin(), covers.end(),
              [](const Cover& left, const Cover& right) { return left.begin < right.begin; });
    const QStringView view(value);
    QString result;
    result.reserve(value.size());
    qsizetype offset = 0;
    for (qsizetype i = 0; i < covers.size(); ++i) {
        const Cover cover = covers[i];
        qsizetype end = cover.end;
        while (i + 1 < covers.size() && covers[i + 1].begin < end)
            end = std::max(end, covers[++i].end);
        result.append(view.mid(offset, cover.begin - offset));
        result.append(cover.mask);
        offset = end;
    }
    result.append(view.mid(offset));
    return result;
}

inline QString TranscriptSanitizer::text(const QString& value) {
    // Every string of every restored item comes through here, command output
    // included, so each pattern first needs the text it cannot match without.
    // Compiling "\\s" per call and parsing whole outputs as URLs once made
    // building a history page cost tens of milliseconds.
    static const QRegularExpression whitespace(QStringLiteral("\\s"));
    if (value.contains(QLatin1Char(':')) && !value.contains(whitespace)) {
        // A drive path, a letter, ':' and a separator, is not a URL: it gets the rules for text.
        // "x://" has an authority, so it is a URL. A drive path that carries a query or a fragment
        // of assignments is redacted as one too.
        static const QRegularExpression drivePath(
            QStringLiteral(R"(\A[A-Za-z]:(?!//)[\\/][^?#]*+(?:#[^?=]*+)?\z)"));
        const QUrl possibleUrl(value);
        if (possibleUrl.isValid() && !possibleUrl.scheme().isEmpty() &&
            !drivePath.match(value).hasMatch())
            return url(value);
    }
    // Each rule finds the word that announces a secret; the value is read from where it ends.
    static const QRegularExpression assignment(
        QStringLiteral(R"((?i)\b(?:token|password|secret|api[_-]?key|authorization)=)"));
    static const QRegularExpression option(
        QStringLiteral(R"((?i)--(?:token|password|secret|api[_-]?key|authorization)\s+)"));
    static const QRegularExpression bearer(QStringLiteral(R"((?i)\bBearer\s+)"));
    const auto inWord = [](QChar c) { return c != u' ' && (c < u'\t' || c > u'\r'); };
    const auto inBearerToken = [](QChar c) {
        static constexpr QLatin1StringView marks("._~+-/=");
        return (c.unicode() < 128 && c.isLetterOrNumber()) || marks.contains(c);
    };
    // Every rule reads the value as it was written and they are masked together: a mask applied
    // first would take away what another rule needs, such as the "@" that ends user information.
    QList<Cover> covers;
    const auto coverValues = [&](const QRegularExpression& rule, const auto& belongs) {
        qsizetype covered = 0;
        for (auto matches = rule.globalMatch(value); matches.hasNext();) {
            const qsizetype begin = matches.next().capturedEnd();
            // A value that starts inside the last one ends where it does; reading it again would
            // make a long run of these words quadratic.
            if (begin < covered)
                continue;
            qsizetype end = begin;
            while (end < value.size() && belongs(value[end]))
                ++end;
            if (end == begin)
                continue;
            covers.append({begin, end, QLatin1StringView("[redacted]")});
            covered = end;
        }
    };
    if (value.contains(QLatin1Char('=')))
        coverValues(assignment, inWord);
    if (value.contains(QLatin1StringView("--")))
        coverValues(option, inWord);
    if (value.contains(QLatin1StringView("bearer"), Qt::CaseInsensitive))
        coverValues(bearer, inBearerToken);
    // A label such as "Ran: curl ..." is prose, not a URL with a "ran" scheme.
    if (value.contains(QLatin1StringView("://")))
        coverLinks(value, false, covers);
    return masked(value, covers);
}

inline QJsonValue TranscriptSanitizer::json(const QJsonValue& value, const QString& key) {
    if (isSensitiveKey(key))
        return QStringLiteral("[redacted]");
    if (value.isObject()) {
        QJsonObject result;
        const auto object = value.toObject();
        // MCP image/audio content blocks carry base64 payloads; model rows keep only a marker.
        // Images are materialized separately (McpToolResultMedia) with size limits.
        const QString blockType = object.value(QStringLiteral("type")).toString();
        const bool inlineMedia =
            (blockType == QStringLiteral("image") || blockType == QStringLiteral("audio")) &&
            object.value(QStringLiteral("data")).isString();
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (inlineMedia && it.key() == QStringLiteral("data"))
                result.insert(it.key(), QStringLiteral("[inline %1 omitted]").arg(blockType));
            else if (it.key() == QStringLiteral("blob") && it.value().isString())
                // Embedded MCP resource contents ({resource:{uri, mimeType, blob}}).
                result.insert(it.key(), QStringLiteral("[inline resource omitted]"));
            else
                result.insert(it.key(), json(it.value(), it.key()));
        }
        return result;
    }
    if (value.isArray()) {
        QJsonArray result;
        for (const auto& item : value.toArray())
            result.append(json(item));
        return result;
    }
    if (value.isString())
        return text(value.toString());
    return value;
}

} // namespace faifocode
#endif
