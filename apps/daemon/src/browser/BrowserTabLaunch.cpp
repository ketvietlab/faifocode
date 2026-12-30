#include "browser/BrowserTabLaunch.h"

#include "CodexBrowserTools.h"

namespace faifocode::daemon::browser_tab {

QJsonObject channel(const QString& socket, const QString& token, const QString& provider) {
    return {{QLatin1String(socketVariable), socket},
            {QLatin1String(tokenVariable), token},
            {QLatin1String(providerVariable), provider}};
}

void addEnvironment(std::optional<browser_tools::ToolLaunch>& launch, const QJsonObject& channel) {
    if (!launch)
        return;
    for (auto it = channel.constBegin(); it != channel.constEnd(); ++it)
        launch->env.insert(it.key(), it.value().toString());
}

void applyCodexChannel(QJsonObject& params, const bool browserInjected) {
    const QJsonObject channel = params.take(QLatin1String(channelParameter)).toObject();
    if (!browserInjected || channel.isEmpty())
        return;
    QJsonObject config = params.value(QStringLiteral("config")).toObject();
    const QString prefix =
        QStringLiteral("mcp_servers.%1.env.").arg(QLatin1String(browser_tools::serverName));
    for (auto it = channel.constBegin(); it != channel.constEnd(); ++it)
        config.insert(prefix + it.key(), it.value());
    params.insert(QStringLiteral("config"), config);
}

} // namespace faifocode::daemon::browser_tab
