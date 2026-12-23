#pragma once

#include <QObject>

namespace faifocode {

// Whether FaifoTerm saves its windows and opens them again when it starts (#613). What it saves for
// each terminal is up to the profile (TerminalProfile::restoreScrollback).
class ResumeSettings final : public QObject {
    Q_OBJECT

  public:
    static constexpr auto settingsKey = "terminal/resume";

    [[nodiscard]] static ResumeSettings& shared();
    // Reads the setting again, so that it is also right when another FaifoTerm changed it.
    [[nodiscard]] static bool isOn();
    void setOn(bool on);

  signals:
    void changed(bool on);
};

} // namespace faifocode
