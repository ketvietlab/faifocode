// The agent's browser tab (browser_tab.view/1): what SessionHost gives its BrowserTabHost.
#include "runtime/SessionHost.h"

#include "browser/BrowserTabHost.h"
#include "browser/BrowserTabLaunch.h"

namespace faifocode::daemon {

QJsonObject SessionHost::browserTabChannel(const QString& sessionId, const qint64 generation) {
    if (agentSocket_.isEmpty())
        return {};
    const auto session = sessions_.constFind(sessionId);
    // Codex forks receive their browser channel before the new conversation is stored.
    const QString provider =
        session == sessions_.cend() ? QStringLiteral("codex") : session->stored.adapter;
    return browser_tab::channel(agentSocket_, browserTabs_->tokenFor(sessionId, generation),
                                provider);
}

void SessionHost::addBrowserTabChannel(QJsonObject& params, const QString& sessionId,
                                       const qint64 generation) {
    if (const QJsonObject channel = browserTabChannel(sessionId, generation); !channel.isEmpty())
        params.insert(QLatin1String(browser_tab::channelParameter), channel);
}

// Every way to stop a turn goes through here, so that each reaches the browser.
QJsonObject SessionHost::interrupt(const QJsonObject& request) {
    const QJsonObject result = interruptTurn(request);
    if (result.value(QStringLiteral("ok")).toBool())
        browserTabs_->turnStopped(request.value(QStringLiteral("session_id")).toString());
    return result;
}

} // namespace faifocode::daemon
