#pragma once

#include <QJsonArray>
#include <QObject>
#include <QVariantMap>

namespace faifocode {
class CodexAppServer;

// Provider capabilities reported by the daemon (`provider.runtime_status`, ADR 0015). Desktop
// gates provider-specific actions such as /compact on these names, never on CLI versions.
class ProviderRuntimeStatus final : public QObject {
    Q_OBJECT
  public:
    explicit ProviderRuntimeStatus(CodexAppServer* server, QObject* parent = nullptr);

    // {"gated": bool, "providers": {id: [capability, ...]}, "setups": {id: guide}}. Direct
    // (test) mode is not gated. A provider that cannot start a turn has its setup guide
    // (ADR 0110, provider_setup::guide); one that is ready has none.
    [[nodiscard]] QVariantMap state() const { return state_; }
    [[nodiscard]] bool supports(const QString& provider, const QString& capability) const;
    // The daemon listed the provider without the capability; false while it has not answered.
    [[nodiscard]] bool refuses(const QString& provider, const QString& capability) const;
    // The daemon was asked and has not answered yet; what it said before may no longer hold.
    [[nodiscard]] bool isChecking() const { return pending_; }
    [[nodiscard]] bool hasSetup(const QString& provider) const;
    // The guide for a turn the provider ended with a coded runtime.error, with the commands
    // the daemon last reported for the provider.
    [[nodiscard]] QVariantMap turnGuide(const QString& provider, const QString& code,
                                        const QString& message, const QString& model) const;
    // `recheck` asks the daemon to forget reported failures and probe again (Check again). It
    // always ends in checked(), even when the state stays as it was; a later refresh that
    // overtakes it answers for it.
    void refresh(bool recheck = false);
    // Exposed for tests: builds the published state from a runtime_status providers array.
    // `remoteHost` names the Linux machine that reported it (provider_setup::guide).
    [[nodiscard]] static QVariantMap stateFrom(const QJsonArray& providers,
                                               const QString& remoteHost = {});
    // The provider a new conversation starts on, given a published `state`: `preferred` (empty
    // is Codex) when it can start a turn, else the first of Codex, Claude, Cursor and Copilot
    // that can, the daemon's own order. `preferred` while the daemon has not answered or when
    // none can, so its setup guide shows.
    [[nodiscard]] static QString readyProvider(const QVariantMap& state, const QString& preferred);
    // ADR 0144: the providers are those of this Linux machine, named in every guide.
    void setRemoteHost(const QString& name) { remoteHost_ = name; }

  signals:
    void changed(const QVariantMap& state);
    // The outcome of a Check again, after changed() when the state differs. `error` is
    // FaifoCode's own sentence: the daemon's and a provider's text never reach the guide.
    void checked(bool ok, const QString& error);

  private:
    void publish(const QVariantMap& state);
    // Ends a waiting Check again; an empty `error` means the daemon answered.
    void finishCheck(const QString& error);

    CodexAppServer* server_;
    QVariantMap state_;
    QJsonArray providers_;
    quint64 generation_{0};
    bool pending_{false};
    bool checkPending_{false};
    QString remoteHost_;
};

} // namespace faifocode
