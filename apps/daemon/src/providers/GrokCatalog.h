#pragma once

#include "providers/ProviderAdapter.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QTemporaryDir>

class QProcess;
class QTimer;

namespace faifocode::daemon {
namespace grok_catalog {
inline constexpr int maximumModels = 256;
inline constexpr int maximumTextLength = 256;
inline constexpr qsizetype maximumOutputBytes = 1024 * 1024;

// What `initialize` reports without opening a session or spending quota.
struct Agent final {
    bool answered{false};
    // `_meta.defaultAuthMethodId`; empty when Grok Build has no sign-in to use.
    QString authMethod;
    QJsonArray models;
};
[[nodiscard]] Agent parseInitialize(const QJsonObject& result);
// The row that leaves the CLI's own default model, when it advertised none.
[[nodiscard]] QJsonArray fallbackModels();

struct Selection final {
    // Empty when the session already uses the requested model.
    QJsonObject setModel;
    QString effort;
    QString error;
};
// `configOptions` of a session/new or session/load result.
[[nodiscard]] Selection select(const QJsonObject& session, const QString& sessionId,
                               const QString& model, const QString& effort);
} // namespace grok_catalog

// A disposable `initialize`-only run of `grok agent stdio`: the sign-in state and the models.
// It never receives a prompt, a folder of the user's or an MCP server.
class GrokProbe final : public QObject {
  public:
    using Done = std::function<void(const grok_catalog::Agent&)>;
    explicit GrokProbe(QObject* parent = nullptr, int timeoutMs = 20000, int freshMs = 30000);
    ~GrokProbe() override;
    void get(const QString& executable, Done done);
    void stop();
    // The next get() asks Grok Build again.
    void invalidate();
    // The last answer, for callers that cannot wait.
    [[nodiscard]] const grok_catalog::Agent& last() const { return agent_; }

  private:
    void drain();
    void finish();

    QProcess* process_;
    QTimer* timer_;
    QTemporaryDir directory_;
    QDeadlineTimer fresh_;
    QString executable_;
    QByteArray buffer_;
    grok_catalog::Agent agent_;
    QList<Done> waiters_;
    int freshMs_;
    bool running_{false};
    bool stale_{false};
};
} // namespace faifocode::daemon
