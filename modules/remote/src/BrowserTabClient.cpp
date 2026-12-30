// SPDX-License-Identifier: MPL-2.0
#include "BrowserTabClient.h"

#include "DaemonClient.h"

#include <QJsonArray>
#include <QSet>

namespace faifocode::remote {
namespace {

// The contract's limit on the image; base64 of anything larger is not decoded.
constexpr qsizetype maximumEncodedImage = (512 * 1024 + 2) / 3 * 4;
constexpr int maximumPages = 64;
constexpr int maximumTitle = 256;
constexpr int maximumAddress = 4096;
constexpr int maximumViewport = 16384;

// Page text goes into a tab title and a tooltip: one line, and nothing that reorders it. The
// daemon cleans it too.
QString plain(const QString& text, const int maximum) {
    QString clean;
    clean.reserve(qMin<qsizetype>(text.size(), maximum));
    for (const QChar character : text) {
        const ushort code = character.unicode();
        const bool bidirectional = code == 0x061c || code == 0x200e || code == 0x200f ||
                                   (code >= 0x202a && code <= 0x202e) ||
                                   (code >= 0x2066 && code <= 0x2069);
        if (bidirectional)
            continue;
        clean += character.category() == QChar::Other_Control || code == 0x2028 || code == 0x2029
                     ? QChar(u' ')
                     : character;
        if (clean.size() >= maximum)
            break;
    }
    return clean.simplified();
}

} // namespace

const BrowserTabClient::Page* BrowserTabClient::Conversation::page(const QString& pageId) const {
    for (const Page& candidate : pages)
        if (candidate.id == pageId)
            return &candidate;
    return nullptr;
}

BrowserTabClient::BrowserTabClient(DaemonClient* daemon, QObject* parent)
    : QObject(parent), daemon_(daemon) {
    if (daemon_ == nullptr)
        return;
    connect(daemon_, &DaemonClient::readyChanged, this, [this](const bool ready) {
        // A watch ends with its connection; the pages stay until the daemon has said again.
        watch_ = {};
        if (ready)
            onReady();
        emit availabilityChanged();
    });
    connect(daemon_, &DaemonClient::noticeReceived, this, &BrowserTabClient::onEvent);
    if (daemon_->isReady())
        onReady();
}

bool BrowserTabClient::isAvailable() const {
    const QString name = QString::fromLatin1(feature);
    return daemon_ != nullptr && daemon_->isReady() && daemon_->hasFeature(name);
}

void BrowserTabClient::onReady() {
    if (!isAvailable()) {
        // Not a page that is over: there are no pages to show at all.
        conversations_.clear();
        emit supportLost();
        return;
    }
    daemon_->call(
        QStringLiteral("browser_tab.subscribe"), {}, {}, -1,
        [self = QPointer<BrowserTabClient>(this)](const QJsonObject& result, const QString& error) {
            if (!self || !error.isEmpty())
                return;
            QSet<QString> listed;
            for (const auto& value : result.value(QStringLiteral("conversations")).toArray()) {
                const QJsonObject state = value.toObject();
                listed.insert(state.value(QStringLiteral("session_id")).toString());
                self->accept(state);
            }
            // What the daemon no longer knows of, after it restarted, is over.
            for (const QString& sessionId : self->conversations_.keys()) {
                if (listed.contains(sessionId))
                    continue;
                self->conversations_.remove(sessionId);
                emit self->conversationChanged(sessionId);
            }
        });
}

void BrowserTabClient::accept(const QJsonObject& state) {
    const QString sessionId = state.value(QStringLiteral("session_id")).toString();
    if (sessionId.isEmpty())
        return;
    Conversation conversation;
    const QJsonObject window = state.value(QStringLiteral("window")).toObject();
    if (window.value(QStringLiteral("mode")) == QStringLiteral("headless"))
        conversation.windowFallbackReason =
            window.value(QStringLiteral("fallback_reason")).toString();
    conversation.activePageId = state.value(QStringLiteral("active_page_id")).toString();
    for (const auto& value : state.value(QStringLiteral("pages")).toArray()) {
        const QJsonObject row = value.toObject();
        Page page;
        page.id = row.value(QStringLiteral("page_id")).toString();
        if (page.id.isEmpty() || conversation.page(page.id) != nullptr)
            continue;
        page.title = plain(row.value(QStringLiteral("title")).toString(), maximumTitle);
        page.origin = plain(row.value(QStringLiteral("origin")).toString(), maximumAddress);
        page.address = plain(row.value(QStringLiteral("address")).toString(), maximumAddress);
        page.viewport =
            QSize(qBound(0, row.value(QStringLiteral("width")).toInt(), maximumViewport),
                  qBound(0, row.value(QStringLiteral("height")).toInt(), maximumViewport));
        page.refused = row.value(QStringLiteral("state")).toString() == QStringLiteral("refused");
        page.windowed = !page.refused && row.value(QStringLiteral("windowed")).toBool();
        conversation.pages.append(page);
        if (conversation.pages.size() >= maximumPages)
            break;
    }
    for (const auto& value : state.value(QStringLiteral("closed")).toArray()) {
        const QJsonObject row = value.toObject();
        conversation.closed.insert(row.value(QStringLiteral("page_id")).toString(),
                                   row.value(QStringLiteral("reason")).toString());
    }
    // A page-closure notice can arrive after the worker exits, before the user opens
    // Settings. Keep the reason for this conversation through that notice.
    if (window.isEmpty() && conversation.pages.isEmpty() && !conversation.closed.isEmpty()) {
        const auto previous = conversations_.constFind(sessionId);
        if (previous != conversations_.cend())
            conversation.windowFallbackReason = previous->windowFallbackReason;
    }
    conversations_.insert(sessionId, conversation);
    emit conversationChanged(sessionId);
}

void BrowserTabClient::showWindow(const QString& sessionId, const QString& pageId) {
    const auto conversation = this->conversation(sessionId);
    const auto* page = conversation.page(pageId);
    if (page && page->windowed)
        send(QStringLiteral("browser_tab.show_window"),
             {{QStringLiteral("session_id"), sessionId}, {QStringLiteral("page_id"), pageId}});
}

void BrowserTabClient::send(const QString& type, const QJsonObject& payload) {
    // Not queued while disconnected: after a reconnect the desktop asks afresh.
    if (isAvailable())
        daemon_->call(type, payload, {}, -1, [](const QJsonObject&, const QString&) {});
}

void BrowserTabClient::endWatch() {
    if (!watch_.watchId.isEmpty())
        send(QStringLiteral("browser_tab.unwatch"), {{QStringLiteral("watch_id"), watch_.watchId}});
    watch_ = {};
}

void BrowserTabClient::watch(const QString& sessionId, const QString& pageId) {
    if (watch_.sessionId == sessionId && watch_.pageId == pageId)
        return;
    endWatch();
    if (sessionId.isEmpty() || pageId.isEmpty() || !isAvailable())
        return;
    const quint64 serial = ++watchSerial_;
    watch_ = {sessionId, pageId, {}, serial};
    daemon_->call(QStringLiteral("browser_tab.watch"),
                  {{QStringLiteral("session_id"), sessionId}, {QStringLiteral("page_id"), pageId}},
                  {}, -1,
                  [self = QPointer<BrowserTabClient>(this), serial](const QJsonObject& result,
                                                                    const QString& error) {
                      if (!self)
                          return;
                      const QString watchId = result.value(QStringLiteral("watch_id")).toString();
                      if (self->watch_.serial == serial) {
                          // not_found and limit_reached: the next time the page comes into view
                          // asks again.
                          if (!error.isEmpty() || watchId.isEmpty())
                              self->watch_ = {};
                          else
                              self->watch_.watchId = watchId;
                      } else if (!watchId.isEmpty()) {
                          self->send(QStringLiteral("browser_tab.unwatch"),
                                     {{QStringLiteral("watch_id"), watchId}});
                      }
                  });
}

void BrowserTabClient::next(const QString& sessionId, const QString& pageId, const qint64 frame) {
    if (watch_.sessionId != sessionId || watch_.pageId != pageId || watch_.watchId.isEmpty())
        return;
    send(QStringLiteral("browser_tab.next"),
         {{QStringLiteral("watch_id"), watch_.watchId}, {QStringLiteral("frame"), frame}});
}

void BrowserTabClient::onEvent(const QString& type, const QJsonObject& payload) {
    if (type == QStringLiteral("browser_tab.pages")) {
        if (isAvailable())
            accept(payload);
        return;
    }
    // The rest belongs to a watch: a late one of another page or conversation is dropped here.
    if (watch_.watchId.isEmpty() ||
        payload.value(QStringLiteral("watch_id")).toString() != watch_.watchId)
        return;
    if (type == QStringLiteral("browser_tab.watch_ended")) {
        watch_ = {};
        return;
    }
    if (payload.value(QStringLiteral("page_id")).toString() != watch_.pageId)
        return;
    if (type == QStringLiteral("browser_tab.activity")) {
        std::optional<QPointF> point;
        if (payload.value(QStringLiteral("x")).isDouble() &&
            payload.value(QStringLiteral("y")).isDouble())
            point = QPointF(payload.value(QStringLiteral("x")).toDouble(),
                            payload.value(QStringLiteral("y")).toDouble());
        emit activityReceived(watch_.sessionId, watch_.pageId,
                              payload.value(QStringLiteral("action")).toString(), point);
        return;
    }
    if (type != QStringLiteral("browser_tab.frame"))
        return;
    const qint64 frame = payload.value(QStringLiteral("frame")).toInteger();
    const QString data = payload.value(QStringLiteral("data")).toString();
    QImage picture;
    if (data.size() <= maximumEncodedImage)
        picture.loadFromData(QByteArray::fromBase64(data.toLatin1()), "JPEG");
    if (picture.isNull()) {
        // It will never be painted, and the next one must still come.
        next(watch_.sessionId, watch_.pageId, frame);
        return;
    }
    emit frameReceived(watch_.sessionId, watch_.pageId, frame, picture);
}

} // namespace faifocode::remote
