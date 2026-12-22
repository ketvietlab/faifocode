#pragma once

#include "terminal/TerminalProfile.h"

#include <QList>
#include <QObject>
#include <QString>

namespace faifocode {

// The user's terminal profiles in menu order, and the one new tabs open with. There is always at
// least one. They are kept together under one QSettings key, so a change is written whole.
class TerminalProfileStore final : public QObject {
    Q_OBJECT

  public:
    static constexpr auto settingsKey = "terminal/profiles";
    // The built-in profile. It follows the app's light and dark appearance.
    static constexpr auto standardId = "standard";

    explicit TerminalProfileStore(QObject* parent = nullptr);
    // The application's own store, shared by its windows.
    [[nodiscard]] static TerminalProfileStore& shared();

    [[nodiscard]] const QList<TerminalProfile>& profiles() const { return profiles_; }
    [[nodiscard]] const QString& defaultId() const { return defaultId_; }
    [[nodiscard]] int indexOf(const QString& id) const;
    // The profile with this id, or the default one when there is none, such as after its removal.
    [[nodiscard]] const TerminalProfile& profile(const QString& id) const;
    [[nodiscard]] const TerminalProfile& defaultProfile() const { return profile(defaultId_); }

    // Each change is saved at once and announced by changed(). Adding and duplicating return the
    // new profile's id; its name gets a number when another profile has it.
    QString add();
    QString duplicate(const QString& id);
    void update(const TerminalProfile& profile);
    void move(const QString& id, int index);
    void setDefault(const QString& id);
    // The last profile stays. Removing the default one makes the first of the others the default.
    bool remove(const QString& id);

    // Reads the saved profiles again.
    void reload();

  signals:
    void changed();

  private:
    void load();
    void save();
    QString insert(TerminalProfile profile, qsizetype index);

    QList<TerminalProfile> profiles_;
    QString defaultId_;
};

} // namespace faifocode
