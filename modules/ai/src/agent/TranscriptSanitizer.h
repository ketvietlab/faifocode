#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>

// QtCore-only redaction shared by persisted retention excerpts and transcript presentation.
#ifndef Q_MOC_RUN
namespace faifocode {
class TranscriptSanitizer final {
  public:
    [[nodiscard]] static bool isSensitiveKey(const QString& key);
    [[nodiscard]] static QString text(QString value);
    [[nodiscard]] static QString url(const QString& value);
    [[nodiscard]] static QJsonValue json(const QJsonValue& value, const QString& key = {});

  private:
    [[nodiscard]] static QRegularExpression embeddedUrlPattern(bool endsAtQuotedList);
    [[nodiscard]] static bool secretBeyondQuote(const QString& cut, const QString& whole);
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

inline QString TranscriptSanitizer::url(const QString& value) {
    QUrl parsed(value);
    if (!parsed.isValid() || parsed.scheme().isEmpty())
        return value;
    if (!parsed.userName().isEmpty() || !parsed.password().isEmpty()) {
        parsed.setUserName(QStringLiteral("redacted"));
        parsed.setPassword(QStringLiteral("redacted"));
    }
    QUrlQuery query(parsed);
    const auto items = query.queryItems(QUrl::FullyDecoded);
    query.clear();
    for (const auto& item : items) {
        query.addQueryItem(item.first,
                           isSensitiveKey(item.first) ? QStringLiteral("[redacted]") : item.second);
    }
    parsed.setQuery(query);
    if (parsed.hasFragment() && parsed.fragment().contains(QLatin1Char('='))) {
        QUrlQuery fragmentQuery(parsed.fragment(QUrl::FullyDecoded));
        const auto fragmentItems = fragmentQuery.queryItems(QUrl::FullyDecoded);
        fragmentQuery.clear();
        for (const auto& item : fragmentItems) {
            fragmentQuery.addQueryItem(item.first, isSensitiveKey(item.first)
                                                       ? QStringLiteral("[redacted]")
                                                       : item.second);
        }
        parsed.setFragment(fragmentQuery.toString(QUrl::FullyDecoded));
    }
    return parsed.toString(QUrl::FullyEncoded);
}

inline QRegularExpression TranscriptSanitizer::embeddedUrlPattern(bool endsAtQuotedList) {
    // The scheme starts at the first letter of the scheme-character run before "://". Matching
    // starts only at such a run and never backtracks into it, so long output without "://"
    // stays linear when PCRE2 runs without JIT.
    // A single quote may belong to the URL or close the quoting around it, and guessing wrong
    // leaves the rest of a credential or of a sensitive value as written. So it belongs to the
    // URL unless the next URL follows it, directly or after punctuation; or punctuation leads
    // from it to the next quoted string when a quote also opened this URL (group 1, only if
    // endsAtQuotedList); or, after the authority, only punctuation follows it up to the end of
    // the word. A host has no quote, so one there ends the URL.
    QString quote =
        QStringLiteral(R"re('(?![,;:|+(){}\[\]]*+[A-Za-z][A-Za-z0-9+.-]*+://<quotedList>))re");
    quote.replace(QLatin1StringView("<quotedList>"),
                  endsAtQuotedList ? QStringLiteral(R"re(|[,;:|+(){}\[\]]++(?(1)'|(?!)))re")
                                   : QString());
    QString pattern = QStringLiteral(
        R"re((')?+(?<![A-Za-z0-9+.-])[0-9+.-]*+([A-Za-z][A-Za-z0-9+.-]*+://(?=[^\s"<>]))re"
        // user information
        R"re((?:(?:[^\s"'<>/?#@]++|<quote>)*+@)*+)re"
        // host and port
        R"re([^\s"'<>/?#]*+)re"
        // path, query and fragment
        R"re((?:[/?#](?:[^\s"'<>]++|<quote>(?![,;:.!?|&(){}\[\]]*+(?:[\s"<>]|$)))*+)?+))re");
    pattern.replace(QLatin1StringView("<quote>"), quote);
    return QRegularExpression(pattern);
}

inline bool TranscriptSanitizer::secretBeyondQuote(const QString& cut, const QString& whole) {
    static const QRegularExpression delimiter(QStringLiteral("[/?#]"));
    const qsizetype authority = cut.indexOf(QLatin1StringView("://")) + 3;
    if (cut.indexOf(delimiter, authority) >= 0) {
        const QUrl parsed(whole);
        const auto query = QUrlQuery(parsed).queryItems(QUrl::FullyDecoded);
        const auto fragment =
            QUrlQuery(parsed.fragment(QUrl::FullyDecoded)).queryItems(QUrl::FullyDecoded);
        for (const auto& items : {query, fragment}) {
            for (const auto& item : items) {
                if (isSensitiveKey(item.first))
                    return true;
            }
        }
        return false;
    }
    // Cut inside the authority. Only "name:start-of-password" with an "@" still to come reads
    // as user information; a lone host followed by quoted mail addresses is ordinary text.
    QStringView host = QStringView(cut).mid(authority);
    host = host.mid(host.lastIndexOf(QLatin1Char('@')) + 1);
    if (host.startsWith(QLatin1Char('[')))
        host = host.mid(host.indexOf(QLatin1Char(']')) + 1);
    const qsizetype colon = host.indexOf(QLatin1Char(':'));
    if (colon < 0)
        return false;
    const qsizetype end = whole.indexOf(delimiter, cut.size());
    const QStringView rest = QStringView(whole).mid(cut.size(), end < 0 ? -1 : end - cut.size());
    const qsizetype at = rest.indexOf(QLatin1Char('@'));
    if (at < 0)
        return false;
    for (const QChar character : host.mid(colon + 1)) {
        if (!character.isDigit())
            return true;
    }
    // "host:8080','key':'name@host" has more quoting before the "@" than one split password.
    return rest.left(at).count(QLatin1Char('\'')) == 2;
}

inline QString TranscriptSanitizer::text(QString value) {
    // Every string of every restored item comes through here, command output
    // included, so each pattern first needs the text it cannot match without.
    // Compiling "\\s" per call and parsing whole outputs as URLs once made
    // building a history page cost tens of milliseconds.
    static const QRegularExpression whitespace(QStringLiteral("\\s"));
    if (value.contains(QLatin1Char(':')) && !value.contains(whitespace)) {
        // A drive path, a letter, ':' and a separator, is not a URL: rewriting "C:/…" would
        // lower its letter and percent-encode the name. "x://" has an authority, so it is a URL.
        // A drive path that carries a query or a fragment of assignments is redacted as one too.
        static const QRegularExpression drivePath(
            QStringLiteral(R"(\A[A-Za-z]:(?!//)[\\/][^?#]*+(?:#[^?=]*+)?\z)"));
        const QUrl possibleUrl(value);
        if (possibleUrl.isValid() && !possibleUrl.scheme().isEmpty() &&
            !drivePath.match(value).hasMatch())
            return url(value);
    }
    static const QRegularExpression assignment(
        QStringLiteral(R"((?i)\b(token|password|secret|api[_-]?key|authorization)=([^\s]+))"));
    static const QRegularExpression option(QStringLiteral(
        R"((?i)(--(?:token|password|secret|api[_-]?key|authorization)\s+)([^\s]+))"));
    static const QRegularExpression bearer(
        QStringLiteral(R"((?i)(\bBearer\s+)([A-Za-z0-9._~+\-/=]+))"));
    if (value.contains(QLatin1Char('=')))
        value.replace(assignment, QStringLiteral("\\1=[redacted]"));
    if (value.contains(QLatin1StringView("--")))
        value.replace(option, QStringLiteral("\\1[redacted]"));
    if (value.contains(QLatin1StringView("bearer"), Qt::CaseInsensitive))
        value.replace(bearer, QStringLiteral("\\1[redacted]"));
    if (!value.contains(QLatin1StringView("://")))
        return value;
    // A label such as "Ran: curl ..." is prose, not a URL with a "ran" scheme.
    // Sanitize embedded URLs separately without percent-encoding the whole label.
    // A URL glued to the one before it is read as part of that one's path or query, and rewriting
    // that one can disguise it. So plain user information goes first, wherever its URL starts.
    static const QRegularExpression plainUser(QStringLiteral(
        R"re((?<![A-Za-z0-9+.-])([0-9+.-]*+[A-Za-z][A-Za-z0-9+.-]*+://)(?:[^\s"'<>/?#@]*+@)++)re"));
    value.replace(plainUser, QStringLiteral("\\1redacted:redacted@"));
    static const QRegularExpression embeddedUrl = embeddedUrlPattern(true);
    static const QRegularExpression wholeUrl = embeddedUrlPattern(false);
    static const QRegularExpression quotedNext(
        QStringLiteral(R"('[,;:|+(){}\[\]]++'(?![A-Za-z][A-Za-z0-9+.-]*+://))"));
    // Matches share the input QString. Mutating it per URL detaches/copies the entire
    // remaining text each time; build one output while traversing the immutable input.
    auto matches = embeddedUrl.globalMatch(value);
    if (!matches.hasNext())
        return value;
    QString result;
    result.reserve(value.size());
    qsizetype offset = 0;
    while (matches.hasNext()) {
        // globalMatch has checked the subject; checking it again per URL is quadratic.
        constexpr auto anchored = QRegularExpression::AnchorAtOffsetMatchOption |
                                  QRegularExpression::DontCheckSubjectStringMatchOption;
        const auto match = matches.next();
        const qsizetype start = match.capturedStart(2);
        if (start < offset)
            continue;
        QString link = match.captured(2);
        // A quoted URL ends where the next quoted string seems to start, unless reading on
        // shows that the quote was inside a password or a query, not around them.
        if (!match.capturedView(1).isEmpty() &&
            quotedNext.match(value, match.capturedEnd(2), QRegularExpression::NormalMatch, anchored)
                .hasMatch()) {
            const QString whole =
                wholeUrl.match(value, start, QRegularExpression::NormalMatch, anchored).captured(2);
            if (whole.size() > link.size() && secretBeyondQuote(link, whole))
                link = whole;
        }
        result.append(QStringView(value).mid(offset, start - offset));
        result.append(url(link));
        offset = start + link.size();
    }
    result.append(QStringView(value).mid(offset));
    return result;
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
