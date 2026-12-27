#pragma once

#include "app/SettingsClaudeCredentials.h"
#include <QJsonArray>
#include <QPointer>
#include <QSet>
#include <QVariantMap>
#include <QWidget>

#include <functional>

class QLabel;
class QVBoxLayout;

namespace faifocode {

// Settings → Providers: the agent CLI versions the daemon found and whether FaifoCode supports
// them (ADR 0015). Read-only; the daemon owns detection and the supported ranges. Below them,
// the daemon's idle compaction choice (ADR 0139) and Claude API access, both through
// `credentials`: its "agentOptions.*" operations are the daemon's agent options.
class ProviderRuntimeStatus;

class SettingsProvidersPage final : public QWidget {
    Q_OBJECT

  public:
    // Answers with the daemon's `provider.runtime_status` providers, or an error. `recheck` is
    // Check again: the daemon forgets reported failures and probes again (ADR 0110).
    using Reply = std::function<void(const QJsonArray& providers, const QString& error)>;
    using Fetcher = std::function<void(bool recheck, Reply)>;

    explicit SettingsProvidersPage(Fetcher fetcher, QWidget* parent = nullptr,
                                   SettingsClaudeCredentials::Requester credentials = {});

    void refresh(bool recheck = false);
    // Where an install card's "typed, waiting for Return" state lives; without it the cards
    // only show what the daemon reports.
    void setInstallStatus(ProviderRuntimeStatus* status);
    [[nodiscard]] const QJsonArray& providers() const noexcept { return providers_; }

    // Short user-facing label for a support status ("supported", "outdated", ...).
    [[nodiscard]] static QString statusText(const QString& status);

  signals:
    void refreshed();
    // From a setup guide (#170): a command to type into a terminal, unrun; another Settings page.
    void typeInTerminalRequested(const QString& command);
    void sectionRequested(const QString& id);
    void linkRequested(const QString& url);

  private:
    void apply(const QJsonArray& providers, const QString& error);

    Fetcher fetcher_;
    QLabel* status_{nullptr};
    QWidget* list_{nullptr};
    QVBoxLayout* listLayout_{nullptr};
    QJsonArray providers_;
    quint64 generation_{0};
    // Providers whose guide asked to check again; a guide that stays says so.
    QSet<QString> checking_;
    QPointer<ProviderRuntimeStatus> installs_;
    // The install cards last drawn, to redraw only when one moves on.
    QVariantMap drawn_;
};

} // namespace faifocode
