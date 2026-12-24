#include "terminal/TerminalOsc.h"

#include <QDir>
#include <QStringDecoder>

#include <algorithm>

namespace faifocode {
namespace {

bool isControl(const QChar character) { return character.category() == QChar::Other_Control; }

std::optional<QString> decode(const QByteArray& encoded) {
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString text = decoder(QByteArray::fromPercentEncoding(encoded));
    return decoder.hasError() ? std::nullopt : std::optional(text);
}

void readCommand(const QByteArray& encoded, const bool truncated, TerminalPromptMark& mark) {
    const std::optional<QString> decoded = decode(encoded);
    // Cut inside a character or not UTF-8: the text on the screen is the better source.
    if (!decoded)
        return;
    mark.commandIsExact = !truncated && decoded->size() <= maximumTerminalCommandLength;
    const QString text = decoded->left(maximumTerminalCommandLength);
    mark.command.reserve(text.size());
    for (const QChar character : text) {
        if (isControl(character) && character != QLatin1Char('\n') &&
            character != QLatin1Char('\t')) {
            mark.commandIsExact = false;
            continue;
        }
        mark.command.append(character);
    }
    if (mark.command.trimmed().isEmpty()) {
        mark.command.clear();
        mark.commandIsExact = false;
    }
}

} // namespace

bool isThisComputer(const QString& host, const QString& localHostName) {
    const auto normalized = [](QString name) {
        name = name.toLower();
        if (name.endsWith(QLatin1String(".local")))
            name.chop(6);
        return name;
    };
    const QString name = normalized(host);
    return name.isEmpty() || name == QLatin1String("localhost") ||
           name == normalized(localHostName);
}

bool TerminalOscReader::append(const VTermStringFragment& fragment) {
    if (fragment.initial) {
        text_.clear();
        truncated_ = false;
    }
    const auto length = static_cast<qsizetype>(fragment.len);
    const qsizetype kept = std::min(length, maximumBytes - text_.size());
    text_.append(fragment.str, kept);
    truncated_ = truncated_ || kept < length;
    return fragment.final;
}

std::optional<TerminalPromptMark> parsePromptMark(const QByteArray& text, const bool truncated) {
    const QList<QByteArray> fields = text.split(';');
    if (fields.constFirst().size() != 1)
        return std::nullopt;

    TerminalPromptMark mark;
    switch (fields.constFirst().front()) {
    case 'A':
        // The prompt of a continuation line or the one on the right belongs to the prompt above.
        for (const QByteArray& field : fields)
            if (field.startsWith("k=") && field != "k=i")
                return std::nullopt;
        mark.kind = TerminalPromptMark::Kind::Prompt;
        return mark;
    case 'B':
        mark.kind = TerminalPromptMark::Kind::Input;
        return mark;
    case 'C':
        mark.kind = TerminalPromptMark::Kind::Output;
        for (const QByteArray& field : fields)
            if (field.startsWith("cmdline_url="))
                readCommand(field.sliced(12), truncated, mark);
        return mark;
    case 'D': {
        mark.kind = TerminalPromptMark::Kind::Finished;
        bool valid = false;
        const int exitCode = fields.size() > 1 ? fields.at(1).toInt(&valid) : 0;
        if (valid)
            mark.exitCode = exitCode;
        return mark;
    }
    default:
        return std::nullopt;
    }
}

std::optional<QString> parseWorkingDirectory(const QByteArray& text, const bool truncated,
                                             const QString& localHostName) {
    static const QByteArray scheme("file://");
    if (truncated || !text.startsWith(scheme))
        return std::nullopt;
    const qsizetype pathStart = text.indexOf('/', scheme.size());
    if (pathStart < 0)
        return std::nullopt;
    const std::optional<QString> decoded = decode(text.sliced(pathStart));
    if (!decoded || std::any_of(decoded->cbegin(), decoded->cend(), isControl))
        return std::nullopt;
    const QString host = QString::fromUtf8(text.sliced(scheme.size(), pathStart - scheme.size()));
    if (!isThisComputer(host, localHostName))
        return QString();
    QString path = *decoded;
    // file:///C:/folder
    if (path.size() > 2 && path.at(2) == QLatin1Char(':') && path.at(1).isLetter())
        path.remove(0, 1);
    return QDir::cleanPath(path);
}

std::optional<QString> parseHyperlink(const QByteArray& text, const bool truncated) {
    const qsizetype separator = text.indexOf(';'); // After parameters, of which none is used.
    if (truncated || separator < 0 || text.size() - separator - 1 > maximumHyperlinkBytes)
        return std::nullopt;
    QStringDecoder decoder(QStringDecoder::Utf8, QStringDecoder::Flag::Stateless);
    const QString target = decoder(text.sliced(separator + 1));
    if (decoder.hasError() || std::any_of(target.cbegin(), target.cend(), isControl))
        return std::nullopt;
    return target;
}

} // namespace faifocode
