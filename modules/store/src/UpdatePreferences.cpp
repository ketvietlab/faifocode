#include "UpdatePreferences.h"

namespace faifocode::store {

UpdatePreferences::UpdatePreferences()
    : settings_(std::make_unique<QSettings>(QStringLiteral("Ketsuite"),
                                            QStringLiteral("FaifoCode Updates"))) {}

UpdatePreferences::UpdatePreferences(const QString& file)
    : settings_(std::make_unique<QSettings>(file, QSettings::IniFormat)) {}

bool UpdatePreferences::automaticChecks() const {
    settings_->sync();
    return settings_->value(QStringLiteral("automaticChecks"), true).toBool();
}

void UpdatePreferences::setAutomaticChecks(const bool enabled) {
    settings_->setValue(QStringLiteral("automaticChecks"), enabled);
    settings_->sync();
}

bool UpdatePreferences::automaticDownloads() const {
    settings_->sync();
    return settings_->value(QStringLiteral("automaticDownloads"), true).toBool();
}

void UpdatePreferences::setAutomaticDownloads(const bool enabled) {
    settings_->setValue(QStringLiteral("automaticDownloads"), enabled);
    settings_->sync();
}

QDateTime UpdatePreferences::lastCheck() const {
    return settings_->value(QStringLiteral("lastCheck")).toDateTime();
}

void UpdatePreferences::setLastCheck(const QDateTime& when) {
    settings_->setValue(QStringLiteral("lastCheck"), when);
}

void UpdatePreferences::noteEngineAttempt(const QString& version, const QDateTime& when) {
    settings_->setValue(QStringLiteral("engineAttemptVersion"), version);
    settings_->setValue(QStringLiteral("engineAttemptAt"), when);
    settings_->sync();
}

void UpdatePreferences::forgetEngineAttemptOfOtherVersions(const QString& version) {
    settings_->sync();
    const QString attempted = settings_->value(QStringLiteral("engineAttemptVersion")).toString();
    if (attempted.isEmpty() || attempted == version)
        return;
    settings_->remove(QStringLiteral("engineAttemptVersion"));
    settings_->remove(QStringLiteral("engineAttemptAt"));
    settings_->sync();
}

bool UpdatePreferences::engineAttemptedRecently(const QString& version,
                                                const QDateTime& now) const {
    settings_->sync();
    const QDateTime at = settings_->value(QStringLiteral("engineAttemptAt")).toDateTime();
    return settings_->value(QStringLiteral("engineAttemptVersion")).toString() == version &&
           at.isValid() && at.secsTo(now) < 24 * 60 * 60;
}

} // namespace faifocode::store
