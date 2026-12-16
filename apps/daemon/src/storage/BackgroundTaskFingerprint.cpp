#include "storage/BackgroundTaskLedger.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>

namespace faifocode::daemon {
QByteArray backgroundTaskFingerprint(QJsonObject request, const QJsonObject& defaults) {
    // A continue names its earlier job and has no spec to resolve (ADR 0143).
    if (request.value("operation") == "continue")
        return QCryptographicHash::hash(QJsonDocument(request).toJson(QJsonDocument::Compact),
                                        QCryptographicHash::Sha256);
    auto execution = request.value("execution_spec").toObject();
    if (request.value("kind") == "agent") {
        for (const auto& key : {"provider", "model", "effort"})
            if (!execution.contains(key))
                execution.insert(key, defaults.value(key));
        // ADR 0143: a retry may spell out the defaults or leave them out. Left out, as jobs
        // accepted before these fields keep their fingerprint.
        if (execution.value("context") == "fresh")
            execution.remove("context");
        if (execution.value("isolation") == "none")
            execution.remove("isolation");
    }
    if (!execution.contains("cwd"))
        execution.insert("cwd", defaults.value("cwd"));
    const auto cwd = execution.value("cwd").toString();
    const auto resolved = defaults.value("resolved_cwd").toString();
    if (!resolved.isEmpty() &&
        (cwd == defaults.value("requested_cwd").toString() || cwd == resolved)) {
        // Accepted cwd/spec never follows a later symlink retarget or deletion.
        execution.insert("cwd", resolved);
    } else {
        const auto path = QDir(defaults.value("cwd").toString()).absoluteFilePath(cwd);
        const auto canonical = QFileInfo(path).canonicalFilePath();
        execution.insert("cwd", canonical.isEmpty() ? QDir::cleanPath(path) : canonical);
    }
    request.insert("execution_spec", execution);
    return QCryptographicHash::hash(QJsonDocument(request).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256);
}

} // namespace faifocode::daemon
