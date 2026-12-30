#include "browser/BrowserTabHost.h"

#include <QRandomGenerator>
#include <QStringList>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <utility>

namespace faifocode::daemon::browser_tab {
namespace {

QJsonObject refusal(const QString& code, const QString& message) {
    return {{QStringLiteral("error_code"), code}, {QStringLiteral("error_message"), message}};
}

// One line of plain text: no control characters and nothing that reorders what follows it.
QString plainText(const QJsonValue& value, const int limit) {
    QString clean;
    const QString text = value.toString();
    clean.reserve(qMin<qsizetype>(text.size(), limit));
    for (const QChar c : text) {
        const char16_t code = c.unicode();
        if (c.category() == QChar::Other_Control || code == 0x061c || code == 0x200e ||
            code == 0x200f || code == 0x2028 || code == 0x2029 ||
            (code >= 0x202a && code <= 0x202e) || (code >= 0x2066 && code <= 0x2069))
            continue;
        if (clean.size() >= limit)
            break;
        clean.append(c);
    }
    if (!clean.isEmpty() && clean.back().isHighSurrogate())
        clean.chop(1);
    return clean;
}

QString idOf(const QJsonValue& value) {
    const QString id = value.toString();
    return id.size() <= Host::maximumIdCharacters ? id : QString{};
}

int sizeOf(const QJsonValue& value) {
    return static_cast<int>(std::clamp<double>(value.toDouble(), 0, 1 << 16));
}

// The newest entries of a list that is longer than a message may carry.
QJsonArray newest(QJsonArray list) {
    while (list.size() > Host::maximumPages)
        list.removeFirst();
    return list;
}

} // namespace

Host::Host(std::function<bool(const QString&, qint64)> current, QObject* parent)
    : QObject(parent), current_(std::move(current)) {}

QString Host::tokenFor(const QString& sessionId, const qint64 generation) {
    for (auto it = tokens_.begin(); it != tokens_.end();) {
        if (it->sessionId != sessionId) {
            ++it;
            continue;
        }
        if (it->generation == generation)
            return it.key();
        it = tokens_.erase(it); // An earlier generation's token ends here.
    }
    QByteArray bytes(32, Qt::Uninitialized);
    QRandomGenerator::system()->generate(bytes.begin(), bytes.end());
    const QString token = QString::fromLatin1(bytes.toHex());
    tokens_.insert(token, {sessionId, generation});
    return token;
}

bool Host::isToken(const QString& token) const {
    const auto found = tokens_.constFind(token);
    return found != tokens_.cend() && current_(found->sessionId, found->generation);
}

void Host::forget(const QString& sessionId) {
    tokens_.removeIf([&](const auto& entry) { return entry.value().sessionId == sessionId; });
    stopped_.remove(sessionId);
    QList<quint64> dropped;
    for (auto it = workers_.cbegin(); it != workers_.cend(); ++it)
        if (it->sessionId == sessionId)
            dropped.append(it.key());
    for (const quint64 connection : std::as_const(dropped))
        workers_.remove(connection);
    closeConversation(sessionId, QStringLiteral("closed"));
    for (const quint64 connection : std::as_const(dropped))
        emit revoked(connection);
}

void Host::workerConnected(const quint64 connection, const QString& token) {
    const Owner owner = tokens_.value(token);
    if (owner.sessionId.isEmpty())
        return;
    workers_.insert(connection, owner);
    // An earlier worker that is still connected must stop its screencasts. Its watches end below,
    // when its pages are no longer there to tell it.
    const quint64 previous = conversations_.value(owner.sessionId).worker;
    if (previous != 0) {
        QSet<QString> watched;
        for (auto it = watches_.cbegin(); it != watches_.cend(); ++it)
            if (it->sessionId == owner.sessionId)
                watched.insert(it->pageId);
        for (const QString& pageId : std::as_const(watched))
            emit outgoing(previous, QStringLiteral("browser_tab.worker.unwatch"),
                          {{QStringLiteral("page_id"), pageId}});
    }
    // The newest worker speaks for the conversation: what an earlier one reported is gone.
    closeConversation(owner.sessionId, QStringLiteral("browser_exited"));
    conversations_[owner.sessionId].worker = connection;
    // A worker without a connection counts as running; this one must still hear of a Stop.
    if (stopped_.contains(owner.sessionId))
        emit outgoing(connection, QStringLiteral("browser_tab.worker.turn"),
                      {{QStringLiteral("state"), QStringLiteral("stopped")}});
}

bool Host::workerMessage(const quint64 connection, const QString& type,
                         const QJsonObject& payload) {
    const bool state = type == QStringLiteral("browser_tab.worker.state");
    const bool activity = type == QStringLiteral("browser_tab.worker.activity");
    const bool frame = type == QStringLiteral("browser_tab.worker.frame");
    if (!state && !activity && !frame)
        return false;
    const Owner owner = workers_.value(connection);
    if (owner.sessionId.isEmpty() || !current_(owner.sessionId, owner.generation))
        return true;
    Conversation& conversation = conversations_[owner.sessionId];
    if (conversation.worker == 0)
        conversation.worker = connection;
    if (conversation.worker != connection)
        return true; // Replaced by a newer worker.
    if (state)
        workerState(connection, owner.sessionId, payload);
    else if (activity)
        workerActivity(owner.sessionId, payload);
    else
        workerFrame(owner.sessionId, payload);
    return true;
}

void Host::workerState(const quint64 worker, const QString& sessionId, const QJsonObject& payload) {
    const QJsonObject windowReport = payload.value(QStringLiteral("window")).toObject();
    const QString mode = windowReport.value(QStringLiteral("mode")).toString();
    const QString fallback = windowReport.value(QStringLiteral("fallback_reason")).toString();
    const bool windowed = mode == QStringLiteral("window");
    QJsonObject window;
    if (windowed) {
        window.insert(QStringLiteral("mode"), mode);
    } else if (mode == QStringLiteral("headless")) {
        window.insert(QStringLiteral("mode"), mode);
        if (fallback == QStringLiteral("no-display") ||
            fallback == QStringLiteral("no-window-engine") ||
            fallback == QStringLiteral("window-launch-failed"))
            window.insert(QStringLiteral("fallback_reason"), fallback);
    }
    QJsonArray pages;
    QHash<QString, QString> states;
    for (const auto& value : newest(payload.value(QStringLiteral("pages")).toArray())) {
        const QJsonObject page = value.toObject();
        const QString id = idOf(page.value(QStringLiteral("page_id")));
        if (id.isEmpty() || states.contains(id))
            continue;
        // Anything but an open page is refused: its pictures are not passed on.
        const QString state = page.value(QStringLiteral("state")) == QStringLiteral("open")
                                  ? QStringLiteral("open")
                                  : QStringLiteral("refused");
        states.insert(id, state);
        QJsonObject reported{
            {QStringLiteral("page_id"), id},
            {QStringLiteral("title"),
             plainText(page.value(QStringLiteral("title")), maximumTitleCharacters)},
            {QStringLiteral("origin"),
             plainText(page.value(QStringLiteral("origin")), maximumAddressCharacters)},
            {QStringLiteral("address"),
             plainText(page.value(QStringLiteral("address")), maximumAddressCharacters)},
            {QStringLiteral("width"), sizeOf(page.value(QStringLiteral("width")))},
            {QStringLiteral("height"), sizeOf(page.value(QStringLiteral("height")))},
            {QStringLiteral("state"), state}};
        if (state == QStringLiteral("open") && page.value(QStringLiteral("windowed")).toBool())
            reported.insert(QStringLiteral("windowed"), true);
        pages.append(reported);
    }
    static const QStringList reasons{QStringLiteral("closed"), QStringLiteral("turn_ended"),
                                     QStringLiteral("browser_exited"), QStringLiteral("crashed")};
    QJsonArray closed;
    QHash<QString, QString> closedReasons;
    for (const auto& value : newest(payload.value(QStringLiteral("closed")).toArray())) {
        const QJsonObject page = value.toObject();
        const QString id = idOf(page.value(QStringLiteral("page_id")));
        const QString reason = page.value(QStringLiteral("reason")).toString();
        if (id.isEmpty() || states.contains(id))
            continue;
        const QString known = reasons.contains(reason) ? reason : QStringLiteral("closed");
        closedReasons.insert(id, known);
        closed.append(
            QJsonObject{{QStringLiteral("page_id"), id}, {QStringLiteral("reason"), known}});
    }
    Conversation& conversation = conversations_[sessionId];
    const QString active = idOf(payload.value(QStringLiteral("active_page_id")));
    const QString activePage = states.contains(active) ? active : QString{};
    if (conversation.activePage == activePage && conversation.pages == pages &&
        conversation.closed == closed && conversation.window == window)
        return;
    conversation.worker = worker;
    conversation.activePage = activePage;
    conversation.pages = pages;
    conversation.closed = closed;
    conversation.window = window;
    for (auto it = states.cbegin(); it != states.cend(); ++it) {
        if (it.value() != QStringLiteral("refused"))
            continue;
        conversation.frames.remove(it.key());
        conversation.askedPast.remove(it.key());
    }
    QList<std::pair<QString, QString>> over;
    for (auto it = watches_.cbegin(); it != watches_.cend(); ++it)
        if (it->sessionId == sessionId && !states.contains(it->pageId))
            over.append({it.key(), closedReasons.value(it->pageId, QStringLiteral("closed"))});
    publish(pagesPayload(sessionId, conversation));
    for (const auto& [watchId, reason] : std::as_const(over))
        endWatch(watchId, reason);
}

void Host::workerActivity(const QString& sessionId, const QJsonObject& payload) {
    static const QStringList actions{QStringLiteral("click"),   QStringLiteral("type"),
                                     QStringLiteral("press"),   QStringLiteral("hover"),
                                     QStringLiteral("select"),  QStringLiteral("scroll"),
                                     QStringLiteral("navigate")};
    const QString pageId = idOf(payload.value(QStringLiteral("page_id")));
    const QString action = payload.value(QStringLiteral("action")).toString();
    const auto shown = page(sessionId, pageId);
    if (!shown || shown->value(QStringLiteral("state")) != QStringLiteral("open") ||
        !actions.contains(action))
        return;
    QJsonObject activity{{QStringLiteral("page_id"), pageId}, {QStringLiteral("action"), action}};
    const QJsonValue x = payload.value(QStringLiteral("x"));
    const QJsonValue y = payload.value(QStringLiteral("y"));
    if (x.isDouble() && y.isDouble() && std::isfinite(x.toDouble()) &&
        std::isfinite(y.toDouble())) {
        activity.insert(QStringLiteral("x"), x);
        activity.insert(QStringLiteral("y"), y);
    }
    for (const QString& watchId : watchesOf(sessionId, pageId)) {
        const Watch watching = watches_.value(watchId);
        // Late, it would only point at where the agent was.
        if (watching.connection == 0 || (room_ && !room_(watching.connection)))
            continue;
        QJsonObject event = activity;
        event.insert(QStringLiteral("watch_id"), watchId);
        emit outgoing(watching.connection, QStringLiteral("browser_tab.activity"), event);
    }
}

void Host::workerFrame(const QString& sessionId, const QJsonObject& payload) {
    const QString pageId = idOf(payload.value(QStringLiteral("page_id")));
    const auto shown = page(sessionId, pageId);
    if (!shown || shown->value(QStringLiteral("state")) != QStringLiteral("open") ||
        watchesOf(sessionId, pageId).isEmpty())
        return;
    const qint64 number = payload.value(QStringLiteral("frame")).toInteger(-1);
    const QString data = payload.value(QStringLiteral("data")).toString();
    const int width = sizeOf(payload.value(QStringLiteral("width")));
    const int height = sizeOf(payload.value(QStringLiteral("height")));
    if (number < 0 || width == 0 || height == 0 || data.isEmpty() ||
        data.size() > maximumImageCharacters ||
        payload.value(QStringLiteral("format")) != QStringLiteral("jpeg"))
        return;
    Frame& frame = conversations_[sessionId].frames[pageId];
    if (number <= frame.number)
        return;
    frame.number = number;
    frame.payload = {{QStringLiteral("page_id"), pageId},
                     {QStringLiteral("frame"), number},
                     {QStringLiteral("width"), width},
                     {QStringLiteral("height"), height},
                     {QStringLiteral("format"), QStringLiteral("jpeg")},
                     {QStringLiteral("data"), data}};
    for (const QString& watchId : watchesOf(sessionId, pageId))
        deliver(watchId);
}

bool Host::handles(const QString& type) {
    return type == QStringLiteral("browser_tab.subscribe") ||
           type == QStringLiteral("browser_tab.watch") ||
           type == QStringLiteral("browser_tab.next") ||
           type == QStringLiteral("browser_tab.unwatch") ||
           type == QStringLiteral("browser_tab.show_window");
}

QJsonObject Host::request(const quint64 connection, const QString& type,
                          const QJsonObject& payload) {
    if (type == QStringLiteral("browser_tab.subscribe")) {
        subscribers_.insert(connection);
        QJsonArray conversations;
        for (auto it = conversations_.cbegin(); it != conversations_.cend(); ++it)
            if (!it->pages.isEmpty() || !it->window.isEmpty())
                conversations.append(pagesPayload(it.key(), *it));
        return {{QStringLiteral("conversations"), conversations}};
    }
    if (type == QStringLiteral("browser_tab.watch"))
        return watch(connection, payload);
    if (type == QStringLiteral("browser_tab.show_window"))
        return showWindow(payload);
    const QString watchId = payload.value(QStringLiteral("watch_id")).toString();
    const auto found = watches_.find(watchId);
    if (found == watches_.end() || found->connection != connection)
        return refusal(QStringLiteral("not_found"), QStringLiteral("There is no such watch."));
    if (type == QStringLiteral("browser_tab.unwatch")) {
        removeWatch(watchId);
        return {};
    }
    // Only for the picture it was sent last; an older one has been overtaken.
    if (payload.value(QStringLiteral("frame")).toInteger(-1) < found->sent)
        return {};
    found->ready = true;
    const QString sessionId = found->sessionId;
    const QString pageId = found->pageId;
    deliver(watchId);
    askForMore(sessionId, pageId);
    return {};
}

QJsonObject Host::showWindow(const QJsonObject& payload) {
    const QString sessionId = payload.value(QStringLiteral("session_id")).toString();
    const QString pageId = idOf(payload.value(QStringLiteral("page_id")));
    const quint64 worker = conversations_.value(sessionId).worker;
    const Owner owner = workers_.value(worker);
    const auto target = page(sessionId, pageId);
    if (!target || !target->value(QStringLiteral("windowed")).toBool() ||
        owner.sessionId != sessionId || !current_(sessionId, owner.generation))
        return refusal(QStringLiteral("not_found"),
                       QStringLiteral("There is no such live window."));
    tellWorker(sessionId, QStringLiteral("browser_tab.worker.show_window"),
               {{QStringLiteral("page_id"), pageId}});
    return {};
}

QJsonObject Host::watch(const quint64 connection, const QJsonObject& payload) {
    const QString sessionId = payload.value(QStringLiteral("session_id")).toString();
    const QString pageId = idOf(payload.value(QStringLiteral("page_id")));
    if (!page(sessionId, pageId))
        return refusal(QStringLiteral("not_found"), QStringLiteral("There is no such page."));
    const auto watching = watchesOf(sessionId, pageId).size();
    if (watching >= maximumWatchesPerPage)
        return refusal(QStringLiteral("limit_reached"),
                       QStringLiteral("This page is already watched twice."));
    const QString watchId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    watches_.insert(watchId, {connection, sessionId, pageId});
    if (watching == 0)
        tellWorker(sessionId, QStringLiteral("browser_tab.worker.watch"),
                   {{QStringLiteral("page_id"), pageId}});
    return {{QStringLiteral("watch_id"), watchId}};
}

void Host::connectionDrained(const quint64 connection) {
    QStringList waiting;
    for (auto it = watches_.cbegin(); it != watches_.cend(); ++it)
        if (it->connection == connection)
            waiting.append(it.key());
    for (const QString& watchId : std::as_const(waiting))
        deliver(watchId);
}

void Host::connectionClosed(const quint64 connection) {
    subscribers_.remove(connection);
    QStringList ended;
    for (auto it = watches_.cbegin(); it != watches_.cend(); ++it)
        if (it->connection == connection)
            ended.append(it.key());
    for (const QString& watchId : std::as_const(ended))
        removeWatch(watchId);
    const Owner owner = workers_.take(connection);
    if (!owner.sessionId.isEmpty() && conversations_.value(owner.sessionId).worker == connection)
        closeConversation(owner.sessionId, QStringLiteral("browser_exited"));
}

void Host::turnStopped(const QString& sessionId) {
    stopped_.insert(sessionId);
    tellTurn(sessionId, QStringLiteral("stopped"));
}

void Host::turnStarting(const QString& sessionId) {
    if (stopped_.remove(sessionId))
        tellTurn(sessionId, QStringLiteral("running"));
}

// Every worker of the conversation: a replaced one must not stay stopped.
void Host::tellTurn(const QString& sessionId, const QString& state) {
    // A send may drop its worker, which changes the map.
    for (const quint64 connection : workers_.keys())
        if (workers_.value(connection).sessionId == sessionId)
            emit outgoing(connection, QStringLiteral("browser_tab.worker.turn"),
                          {{QStringLiteral("state"), state}});
}

std::optional<QJsonObject> Host::page(const QString& sessionId, const QString& pageId) const {
    const auto conversation = conversations_.constFind(sessionId);
    if (conversation == conversations_.cend() || pageId.isEmpty())
        return std::nullopt;
    for (const auto& value : conversation->pages)
        if (value.toObject().value(QStringLiteral("page_id")) == pageId)
            return value.toObject();
    return std::nullopt;
}

QList<QString> Host::watchesOf(const QString& sessionId, const QString& pageId) const {
    QList<QString> ids;
    for (auto it = watches_.cbegin(); it != watches_.cend(); ++it)
        if (it->sessionId == sessionId && it->pageId == pageId)
            ids.append(it.key());
    return ids;
}

QJsonObject Host::pagesPayload(const QString& sessionId, const Conversation& conversation) {
    QJsonObject state{{QStringLiteral("session_id"), sessionId},
                      {QStringLiteral("active_page_id"), conversation.activePage},
                      {QStringLiteral("pages"), conversation.pages},
                      {QStringLiteral("closed"), conversation.closed}};
    if (!conversation.window.isEmpty())
        state.insert(QStringLiteral("window"), conversation.window);
    return state;
}

void Host::publish(const QJsonObject& pages) {
    // A send may drop its client, which changes the set.
    for (const quint64 connection : subscribers_.values())
        if (subscribers_.contains(connection))
            emit outgoing(connection, QStringLiteral("browser_tab.pages"), pages);
}

void Host::closeConversation(const QString& sessionId, const QString& reason) {
    if (!conversations_.contains(sessionId))
        return;
    const Conversation conversation = conversations_.take(sessionId);
    if (!conversation.pages.isEmpty()) {
        Conversation over;
        for (const auto& value : conversation.pages)
            over.closed.append(QJsonObject{
                {QStringLiteral("page_id"), value.toObject().value(QStringLiteral("page_id"))},
                {QStringLiteral("reason"), reason}});
        publish(pagesPayload(sessionId, over));
    }
    QStringList ended;
    for (auto it = watches_.cbegin(); it != watches_.cend(); ++it)
        if (it->sessionId == sessionId)
            ended.append(it.key());
    for (const QString& watchId : std::as_const(ended))
        endWatch(watchId, reason);
}

void Host::endWatch(const QString& watchId, const QString& reason) {
    const quint64 connection = watches_.value(watchId).connection;
    if (connection == 0)
        return;
    removeWatch(watchId);
    emit outgoing(connection, QStringLiteral("browser_tab.watch_ended"),
                  {{QStringLiteral("watch_id"), watchId}, {QStringLiteral("reason"), reason}});
}

void Host::removeWatch(const QString& watchId) {
    if (!watches_.contains(watchId))
        return;
    const Watch ended = watches_.take(watchId);
    if (!watchesOf(ended.sessionId, ended.pageId).isEmpty()) {
        // The one that is left may be the one the worker waits for.
        askForMore(ended.sessionId, ended.pageId);
        return;
    }
    const auto conversation = conversations_.find(ended.sessionId);
    if (conversation == conversations_.end())
        return;
    conversation->frames.remove(ended.pageId);
    conversation->askedPast.remove(ended.pageId);
    if (page(ended.sessionId, ended.pageId))
        tellWorker(ended.sessionId, QStringLiteral("browser_tab.worker.unwatch"),
                   {{QStringLiteral("page_id"), ended.pageId}});
}

void Host::deliver(const QString& watchId) {
    const auto watching = watches_.find(watchId);
    if (watching == watches_.end() || !watching->ready)
        return;
    const auto conversation = conversations_.constFind(watching->sessionId);
    if (conversation == conversations_.cend())
        return;
    const Frame frame = conversation->frames.value(watching->pageId);
    if (frame.number <= watching->sent || (room_ && !room_(watching->connection)))
        return;
    watching->ready = false;
    watching->sent = frame.number;
    const quint64 connection = watching->connection;
    QJsonObject payload = frame.payload;
    payload.insert(QStringLiteral("watch_id"), watchId);
    emit outgoing(connection, QStringLiteral("browser_tab.frame"), payload);
}

void Host::askForMore(const QString& sessionId, const QString& pageId) {
    const auto conversation = conversations_.find(sessionId);
    if (conversation == conversations_.end())
        return;
    const qint64 newestFrame = conversation->frames.value(pageId).number;
    if (newestFrame < 0 || conversation->askedPast.value(pageId, -1) >= newestFrame)
        return;
    const auto ids = watchesOf(sessionId, pageId);
    const bool wanted = std::any_of(ids.cbegin(), ids.cend(), [&](const QString& id) {
        const Watch watching = watches_.value(id);
        return watching.ready && watching.sent >= newestFrame;
    });
    if (!wanted)
        return;
    conversation->askedPast.insert(pageId, newestFrame);
    tellWorker(sessionId, QStringLiteral("browser_tab.worker.next"),
               {{QStringLiteral("page_id"), pageId}, {QStringLiteral("frame"), newestFrame}});
}

void Host::tellWorker(const QString& sessionId, const QString& type, const QJsonObject& payload) {
    const quint64 worker = conversations_.value(sessionId).worker;
    if (worker != 0)
        emit outgoing(worker, type, payload);
}

} // namespace faifocode::daemon::browser_tab
