// ADR 0144: how a transcript of another machine shows that machine's images. MachineImages reads
// them; the rows and the Markdown name what they want and draw what it has.
#include "agent/AgentMessageFormatter.h"
#include "agent/AgentWorkspaceView.h"
#include "agent/ChatMarkdown.h"
#include "agent/MachineImages.h"
#include "agent/McpToolResultMedia.h"
#include "agent/TranscriptNetworkPolicy.h"

#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>

namespace faifocode {
namespace {

bool machineSource(const QUrl& source) {
    return source.toString().startsWith(QLatin1String(mcp_media::machineImagePrefix));
}

QString escapedMarkdown(const QString& text) {
    QString result;
    for (const QChar character : text) {
        if (character.unicode() < 0x80 && character.isPunct())
            result += u'\\';
        result += character.isSpace() ? QChar(u' ') : character;
    }
    // '<', '`', '$', '^', '|', '~', '+' and '=' are symbols, not punctuation, to QChar.
    static const QString symbols = QStringLiteral("<>`|~^$+=");
    for (const QChar symbol : symbols)
        result.replace(symbol, QString(u'\\') + symbol);
    return result;
}

} // namespace

bool AgentWorkspaceView::onOtherMachine() const { return transcriptOnly() || !hostName_.isEmpty(); }

MachineImages* AgentWorkspaceView::machineImages() {
    if (machineImages_ == nullptr) {
        machineImages_ = new MachineImages(this);
        connect(machineImages_, &MachineImages::changed, this, [this] {
            ++machineImageRevision_;
            emit machineImagesChanged();
        });
    }
    return machineImages_;
}

void AgentWorkspaceView::setMachineImageReader(
    std::function<void(const QJsonObject&,
                       const std::function<void(const QJsonObject&, const QString&)>&)>
        reader) {
    machineImages()->setReader(std::move(reader));
}

void AgentWorkspaceView::retryMachineImages() {
    if (machineImages_ != nullptr)
        machineImages_->retry();
}

void AgentWorkspaceView::setExecutionContextSwitched(const bool switched) {
    executionContextSwitched_ = switched;
    machineCheckoutChanged();
}

void AgentWorkspaceView::machineCheckoutChanged() {
    if (!onOtherMachine())
        return;
    const bool known = transcriptOnly() || !executionPath_.isEmpty();
    const bool learned = known && !machineCheckoutKnown_;
    machineCheckoutKnown_ = known;
    if (!known)
        return;
    machineCheckoutUnavailable_ = false;
    // Relay names worktrees by an opaque id, so only the other route knows where the agent runs.
    const bool moved = machineImages()->setRoot(transcriptOnly() ? QString{} : executionPath_,
                                                executionContextSwitched_);
    if (moved || learned) {
        ++machineImageRevision_;
        emit machineImagesChanged();
    }
}

void AgentWorkspaceView::setMachineCheckoutUnavailable(const bool unavailable) {
    if (!onOtherMachine() || transcriptOnly() || executionCheckoutKnown() ||
        machineCheckoutUnavailable_ == unavailable)
        return;
    machineCheckoutUnavailable_ = unavailable;
    ++machineImageRevision_;
    emit machineImagesChanged();
}

QVariantMap AgentWorkspaceView::machineImage(const QString& source) {
    // A path is read in the worktree the agent runs in, which the daemon names soon after the
    // conversation opens; the one it was created in may be another.
    if (!transcriptOnly() && executionPath_.isEmpty() &&
        source.startsWith(QLatin1String(mcp_media::machineImagePrefix) + QStringLiteral("path/")))
        return {{QStringLiteral("source"), QUrl{}},
                {QStringLiteral("reason"),
                 machineCheckoutUnavailable_
                     ? tr("The other computer did not say which worktree the agent is in.")
                     : QString{}},
                {QStringLiteral("loading"), !machineCheckoutUnavailable_}};
    const auto image = machineImages()->image(source);
    return {{QStringLiteral("source"), image.file},
            {QStringLiteral("reason"), image.reason},
            {QStringLiteral("loading"), image.loading()}};
}

QUrl AgentWorkspaceView::shownImage(const QUrl& source) {
    return machineSource(source)
               ? machineImage(source.toString()).value(QStringLiteral("source")).toUrl()
               : source;
}

QString AgentWorkspaceView::machineImageName(const QUrl& source) const {
    return machineImages_ == nullptr ? QString{} : machineImages_->name(source);
}

bool AgentWorkspaceView::machineImageFile(const QUrl& file) const {
    return machineImages_ != nullptr && machineImages_->owns(file);
}

QString AgentWorkspaceView::machineMarkdown(const QString& source) {
    if (!source.contains(QStringLiteral("![")))
        return chat_markdown::prepareForDisplay(source);
    QStringList shown;
    const QString result = chat_markdown::prepareForDisplay(
        source, [this, &shown](const QString& label, const QString& destination) {
            const QUrl url(destination);
            // The image's own bytes, which name no file.
            if (url.scheme() == QLatin1String("data")) {
                shown.append(destination);
                return QStringLiteral("![%1](<%2>)").arg(label, destination);
            }
            const QString path = url.isLocalFile()        ? url.toLocalFile()
                                 : url.scheme().isEmpty() ? url.path(QUrl::FullyDecoded)
                                                          : QString{};
            const QString name =
                escapedMarkdown(path.isEmpty() ? tr("image") : path.section(u'/', -1));
            if (path.isEmpty() || namesAnotherMachine(path) || namesAnotherMachine(url))
                return tr("*Image %1: this link cannot be shown.*").arg(name);
            const auto image = machineImage(mcp_media::machineImageSource(path));
            if (const QUrl file = image.value(QStringLiteral("source")).toUrl(); !file.isEmpty()) {
                shown.append(file.toString(QUrl::FullyEncoded));
                return QStringLiteral("![%1](<%2>)").arg(label, shown.last());
            }
            const QString reason = image.value(QStringLiteral("reason")).toString();
            return reason.isEmpty() ? tr("*Image %1: loading…*").arg(name)
                                    : QStringLiteral("*%1*").arg(
                                          tr("Image %1: %2").arg(name, escapedMarkdown(reason)));
        });
    // The document loads whatever image name its own parser finds, from this disk. The rewrite
    // above reads Markdown its own way, so what the parser finds is checked, and a message where
    // the two differ shows its images as links.
    QTextDocument parsed;
    parsed.setMarkdown(agent_message::qtMarkdownSource(result));
    for (auto block = parsed.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto format = it.fragment().charFormat();
            if (!format.isImageFormat() || shown.contains(format.toImageFormat().name()))
                continue;
            return chat_markdown::prepareForDisplay(source).replace(
                QStringLiteral("!["), QStringLiteral("!") + QChar(0x200B) + u'[');
        }
    }
    return result;
}

} // namespace faifocode
