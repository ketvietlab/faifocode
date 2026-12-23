#include "terminal_app/resume/ResumeSettings.h"

#include <QSettings>

namespace faifocode {

ResumeSettings& ResumeSettings::shared() {
    static ResumeSettings settings;
    return settings;
}

bool ResumeSettings::isOn() {
    QSettings settings;
    settings.sync();
    return settings.value(QLatin1StringView(settingsKey), true).toBool();
}

void ResumeSettings::setOn(const bool on) {
    if (on == isOn())
        return;
    QSettings settings;
    settings.setValue(QLatin1StringView(settingsKey), on);
    settings.sync();
    emit changed(on);
}

} // namespace faifocode
