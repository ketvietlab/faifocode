#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

#include <functional>

namespace faifocode::daemon {

struct ApprovalResolution final {
    bool accepted{false};
    QString errorCode;
    QString message;
    QString resultCode;
    QJsonObject transcriptAnswers{};
    QJsonArray transcriptQuestions{};
};

// Approval details with `request_type` "mcp_tool_call" came from a Codex
// `mcpServer/elicitation/request` and are answered with an MCP elicitation action; every other
// approval is answered with a command/file-change `decision`.
[[nodiscard]] QJsonObject approvalProviderResult(const QJsonObject& details, bool accepted);

class ApprovalBroker final : public QObject {
    Q_OBJECT

  public:
    explicit ApprovalBroker(QObject* parent = nullptr);

    [[nodiscard]] QString request(const QString& sessionId, qint64 generation,
                                  const QJsonValue& providerRequestId, const QString& kind,
                                  const QJsonObject& details, int timeoutMs = 0,
                                  bool managedTask = false, const QJsonObject& localDetails = {});
    [[nodiscard]] ApprovalResolution resolve(const QString& approvalId, const QString& sessionId,
                                             qint64 generation, const QString& expectedKind,
                                             const QJsonObject& resolution);
    // Local clients (this machine and SSH) read the exact question; every other reader, and any
    // caller that does not say, gets the copy that may leave this machine (ApprovalQuestion.h).
    enum class Audience { Outgoing, Local };
    [[nodiscard]] QJsonObject pendingPage(const QString& sessionId, qint64 generation,
                                          const QString& afterId = {},
                                          Audience audience = Audience::Outgoing) const;
    // The exact question of a request still waiting; empty when there is none.
    [[nodiscard]] QJsonObject localDetails(const QString& approvalId) const;
    void cancelPending(const QString& sessionId, qint64 generation,
                       bool includeManagedTasks = true);
    void cancelRequest(const QString& approvalId);
    // #126: true only while a pending request can expire.
    [[nodiscard]] bool expiryTimerActive() const { return expiryTimer_.isActive(); }
    // Async assistant cards belong to one turn; closing them never answers a provider.
    void expireAssistantQuestions(const QString& sessionId, qint64 generation);
    // Expires pending requests without answering them: their provider process is gone or no
    // longer waits for them. Only requests of sessions `ofSession` accepts, or all without one.
    // Returns their provider request ids.
    QList<QJsonValue>
    abandonPending(const std::function<bool(const QString& sessionId)>& ofSession = {},
                   bool includeManagedTasks = false);

  signals:
    void requested(const QString& approvalId, const QString& sessionId, qint64 generation,
                   const QString& kind, const QJsonObject& details, const QString& expiresAt);
    void providerResolutionReady(const QJsonValue& providerRequestId, const QJsonObject& result);
    void providerRequestRejected(const QJsonValue& providerRequestId, const QString& code,
                                 const QString& message);
    void expired(const QString& approvalId, const QString& sessionId, qint64 generation,
                 const QString& kind, int revision);

  private:
    struct Pending final {
        QString sessionId;
        qint64 generation{0};
        QJsonValue providerRequestId;
        QString kind;
        qint64 expiresAtMs{0};
        QJsonObject details;
        int revision{1};
        bool managedTask{false};
        // Never in a signal, the journal or a log: it can hold secrets.
        QJsonObject localDetails;
    };

    void expireRequests();
    void updateExpiryTimer();
    void rememberResolved(const QString& approvalId, const QString& kind);

    QHash<QString, Pending> pending_;
    QSet<QString> deferred_;
    QSet<QString> resolved_;
    QHash<QString, QString> resolvedKinds_;
    QList<QString> resolvedOrder_;
    QTimer expiryTimer_;
};

} // namespace faifocode::daemon
