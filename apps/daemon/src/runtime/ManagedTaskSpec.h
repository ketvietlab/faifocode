#pragma once

#include "storage/BackgroundTaskLedger.h"

#include <functional>

namespace faifocode::daemon {
struct ManagedTaskAdmission final {
    BackgroundTaskIntent intent;
    QJsonObject execution;
    QString errorCode;
    QString error;
};

// Context is obtained from the authenticated owner, not copied from request JSON.
// The host's catalog/workspace policy remains authoritative for every provider.
struct ManagedTaskContext final {
    BackgroundTaskOwner owner;
    QString cwd;
    QString provider;
    QString model;
    QString effort;
    std::function<bool(const QString&)> authorizeCwd;
    std::function<bool(const QString&, const QString&, const QString&)> authorizeAgent;
    QString executionPolicy{"ask"};
    std::function<QJsonObject(const QString&)> pinGitHubRepository{};
};

ManagedTaskAdmission validateManagedTask(const QJsonObject& payload,
                                         const ManagedTaskContext& context);

// The child a session.task.continue request names, as the bridge found it (ADR 0143 §1).
struct ManagedContinueTarget final {
    QJsonObject previous; // the earlier agent job: owned by the caller and ended
    QString sessionId;
    qint64 generation{0};
    QString cwd;
    QString provider;
    QString model;
    QString effort;
    QString executionPolicy; // the child conversation's own policy
};

// Why a continue request is malformed; empty when it is well formed.
QString managedContinueRequestError(const QJsonObject& payload);
// The request as its retry key records it: never equal to a start request.
QJsonObject managedContinueRequest(QJsonObject payload);
ManagedTaskAdmission admitManagedContinue(const QJsonObject& payload,
                                          const ManagedTaskContext& context,
                                          const ManagedContinueTarget& target);
} // namespace faifocode::daemon
