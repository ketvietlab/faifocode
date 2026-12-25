#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantMap>

namespace faifocode {
class CodexAppServer;

// Provider capabilities reported by the daemon (`provider.runtime_status`, ADR 0015). Desktop
// gates provider-specific actions such as /compact on these names, never on CLI versions.
class ProviderRuntimeStatus final : public QObject {
    Q_OBJECT
  public:
    explicit ProviderRuntimeStatus(CodexAppServer* server, QObject* parent = nullptr);

    // {"gated": bool, "providers": {id: [capability, ...]}, "setups": {id: guide},
    // "installs": {id: card}}. Direct (test) mode is not gated. A provider that cannot start a
    // turn has its setup guide (ADR 0110, provider_setup::guide); one that is ready has none.
    // An agent the user installs also has its self-install card (install_guide::card), which a
    // guide repeats under "install".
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
    // `typed` is {id: install_guide::afterTyping's record}; `kept` is {id: the newer version the
    // user chose to keep}.
    [[nodiscard]] static QVariantMap stateFrom(const QJsonArray& providers,
                                               const QString& remoteHost = {},
                                               const QVariantMap& typed = {},
                                               const QVariantMap& kept = {});
    // What noteTyped recorded, and the newer versions dismissInstall kept: stateFrom's inputs.
    [[nodiscard]] QVariantMap typed() const { return typed_; }
    [[nodiscard]] static QVariantMap keptVersions(const QJsonArray& providers);
    // The command of an agent's card was typed into a terminal for the user to run. Until it
    // works the daemon is asked to look for the program again every few seconds, so the card
    // moves on without a restart.
    void noteTyped(const QString& provider, const QString& command);
    // Check again on an install card: refresh(true), and the card says what was found.
    void checkInstall(const QString& provider);
    // Closes the card of a finished install, or keeps the newer version in use.
    void dismissInstall(const QString& provider);
    // The provider a new conversation starts on, given a published `state`: `preferred` (empty
    // is Codex) when it can start a turn, else the first of Codex, Claude, Cursor and Copilot
    // that can, the daemon's own order. `preferred` while the daemon has not answered or when
    // none can, so its setup guide shows.
    [[nodiscard]] static QString readyProvider(const QVariantMap& state, const QString& preferred);
    // ADR 0144: the providers are those of this Linux machine, named in every guide.
    void setRemoteHost(const QString& name) { remoteHost_ = name; }
    [[nodiscard]] QString remoteHost() const { return remoteHost_; }

  signals:
    void changed(const QVariantMap& state);
    // The outcome of a Check again, after changed() when the state differs. `error` is
    // FaifoCode's own sentence: the daemon's and a provider's text never reach the guide.
    void checked(bool ok, const QString& error);

  private:
    void publish(const QVariantMap& state);
    void publishProviders();
    void countCheck(const QString& provider);
    void request(const QJsonObject& params);
    void updatePoll();
    // Ends a waiting Check again; an empty `error` means the daemon answered.
    void finishCheck(const QString& error);

    CodexAppServer* server_;
    QVariantMap state_;
    QJsonArray providers_;
    quint64 generation_{0};
    bool pending_{false};
    bool checkPending_{false};
    QString remoteHost_;
    QVariantMap typed_;
    QString checkingInstall_;
    QTimer poll_;
    qint64 typedAt_{0};
};

} // namespace faifocode
