#include "agent/TranscriptAtlasLinks.h"
#include "agent/ChatMarkdown.h"
#include "agent/TranscriptNetworkPolicy.h"

#include <QSet>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QUrl>

namespace faifocode {
namespace {
class LinkDocument final : public QTextDocument {
    QVariant loadResource(int, const QUrl&) override { return {}; }
};
} // namespace
std::optional<QString> localLinkPath(const QString& link) {
    if (isDrivePath(link)) {
        if (link.contains(u'?') || link.contains(u'#'))
            return std::nullopt;
        // Percent escapes are decoded as they are for a relative link.
        return QUrl::fromPercentEncoding(link.toUtf8()).replace(u'\\', u'/');
    }
    const QUrl url(link);
    if (!url.isValid() || !url.host().isEmpty() || url.hasQuery() || url.hasFragment() ||
        (!url.scheme().isEmpty() && !url.isLocalFile()))
        return std::nullopt;
    return url.isLocalFile() ? url.toLocalFile() : url.path();
}

QStringList transcriptAtlasLinks(const QString& markdown) {
    // This is a convenience receipt, not a reason to parse unbounded transcripts.
    if (markdown.size() > 128 * 1024 ||
        (!markdown.contains(".ketatlas/atlas.json") && !markdown.contains(".ketatlas\\atlas.json")))
        return {};
    LinkDocument document;
    document.setMarkdown(chat_markdown::escapeRawHtml(markdown));
    QStringList result;
    QSet<QString> seen;
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto format = it.fragment().charFormat();
            if (!format.isAnchor() || format.isImageFormat())
                continue;
            const auto href = format.anchorHref();
            if (href.size() > 4096 || seen.contains(href))
                continue;
            const auto path = localLinkPath(href);
            if (!path || !path->endsWith(".ketatlas/atlas.json"))
                continue;
            seen.insert(href);
            result.append(href);
            if (result.size() == 8)
                return result;
        }
    }
    return result;
}
} // namespace faifocode
