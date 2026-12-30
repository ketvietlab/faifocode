#pragma once

#include "BrowserToolLaunch.h"

#include <QJsonObject>
#include <QString>

#include <optional>

namespace faifocode::daemon::browser_tab {

// What the browser server of one conversation needs to report to the daemon. SessionHost puts it
// in a turn's parameters; each adapter takes it out and adds it to the browser server it starts.
inline constexpr auto channelParameter = "browserTabChannel";
inline constexpr auto socketVariable = "FAIFOCODE_BROWSER_TAB_SOCKET";
inline constexpr auto tokenVariable = "FAIFOCODE_BROWSER_TAB_TOKEN";
inline constexpr auto providerVariable = "FAIFOCODE_BROWSER_PROVIDER";
inline constexpr auto feature = "browser_tab.view/1";

[[nodiscard]] QJsonObject channel(const QString& socket, const QString& token,
                                  const QString& provider);
// Without a browser launch there is nothing to add to.
void addEnvironment(std::optional<browser_tools::ToolLaunch>& launch, const QJsonObject& channel);
// Takes the channel out of Codex thread parameters. With the browser server injected, each
// variable becomes its own dotted `config` key: an `env` object would replace the process's
// environment of that server, its origin policy included.
void applyCodexChannel(QJsonObject& params, bool browserInjected);

} // namespace faifocode::daemon::browser_tab
