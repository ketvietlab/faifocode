#pragma once

#include <QJsonObject>
#include <QVariantMap>

namespace faifocode {

// The self-install card (mockups/qt AgentInstallCard) of the agents a user installs: Claude
// Code, Codex, GitHub Copilot, Antigravity and Grok Build. FaifoCode never downloads or updates
// them; it types a command into a terminal and the user presses Return.
//
// Commands and versions are the ones FaifoEngine reports. The vendor, its terms pages and what
// an account or Node.js has to be are facts about the vendor and live here.
//
// A card is a map: provider, phase, name, vendor, title, body, badge, tone ("success" |
// "accent" | "warning" | "danger"), stage (which of the three steps, -1 for none), command,
// installCommand, terms [{label, url}], tested, version, latestOnly, remote, note.
// Phases: install, waiting, detected (installed, sign in next), notfound, outdated, newer,
// damaged, node, ready.
namespace install_guide {

// The card for a runtime_status entry, empty when the provider has nothing to install or sign
// in to. `remoteHost` names the Linux machine that reported it, where FaifoCode types nothing.
[[nodiscard]] QVariantMap card(const QJsonObject& entry, const QString& remoteHost = {});

// `base` after the user had its command typed. `typed` is {from: the phase it was typed in,
// command, checks: how often Check again answered since}. An empty command records a Check
// again on a card nothing was typed from: the card stays and says what was found.
[[nodiscard]] QVariantMap afterTyping(const QVariantMap& base, const QVariantMap& typed);

// Some agents cannot say whether they are signed in until a turn uses them: the sign-in step
// for a typed install that now works. Empty when FaifoEngine knows the sign-in state.
[[nodiscard]] QVariantMap unconfirmed(const QJsonObject& entry, const QString& remoteHost = {});

// The card of a provider whose typed install now works.
[[nodiscard]] QVariantMap ready(const QJsonObject& entry);

// The five agents for the chooser: {provider, name, vendor, needs}.
[[nodiscard]] QVariantList agents();

} // namespace install_guide
} // namespace faifocode
