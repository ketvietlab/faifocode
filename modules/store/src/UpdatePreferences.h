// What the user chose about Store updates, and what was last tried. The desktop writes the
// choices and FaifoEngine reads them, so both open the same settings.
#pragma once

#include <QDateTime>
#include <QSettings>
#include <QString>

#include <memory>

namespace faifocode::store {

class UpdatePreferences {
  public:
    // The settings the desktop and FaifoEngine of one user share.
    UpdatePreferences();
    // An INI file of their own, for tests.
    explicit UpdatePreferences(const QString& file);

    [[nodiscard]] bool automaticChecks() const;
    void setAutomaticChecks(bool enabled);
    [[nodiscard]] bool automaticDownloads() const;
    void setAutomaticDownloads(bool enabled);
    [[nodiscard]] QDateTime lastCheck() const;
    void setLastCheck(const QDateTime& when);
    // FaifoEngine stepped aside for an install while it ran `version`.
    void noteEngineAttempt(const QString& version, const QDateTime& when);
    // Drops the record of an attempt made under another version: that install has arrived.
    void forgetEngineAttemptOfOtherVersions(const QString& version);
    // True for a day after such an attempt left `version` in place.
    [[nodiscard]] bool engineAttemptedRecently(const QString& version, const QDateTime& now) const;

  private:
    std::unique_ptr<QSettings> settings_;
};

} // namespace faifocode::store
