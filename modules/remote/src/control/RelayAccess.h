#pragma once
#include <QCoreApplication>
#include <QString>

// The relay's refusal of an account without the Relay entitlement (ADR 0119 "Entitlement"): the
// code it answers with, and the one text every surface shows for it. The code itself never
// reaches the user.
namespace faifocode::remote {

// The entitlement the relay requires, as the account's session names it.
inline constexpr auto relayEntitlementName = "ketplus.relay";

[[nodiscard]] inline bool relayAccessRefused(const QString& error) {
    return error == QLatin1String("entitlement_required");
}

[[nodiscard]] inline QString relayAccessHint() {
    return QCoreApplication::translate(
        "RelayAccess", "The FaifoCode Relay requires Relay access. Use SSH, which is free, or "
                       "upgrade your KetSuite account to use the Relay.");
}

// `error` as the user reads it: the hint for a refused account, any other error unchanged.
[[nodiscard]] inline QString relayErrorText(const QString& error) {
    return relayAccessRefused(error) ? relayAccessHint() : error;
}

} // namespace faifocode::remote
