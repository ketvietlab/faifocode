#pragma once

#include <QString>

class QComboBox;

namespace faifocode::settings_fonts {

// The family the select holds: its item data, or its text for an item added without data.
QString selectedFamily(const QComboBox* select);
// Selects `family`, adding it under its label when the list does not have it.
void selectFamily(QComboBox* select, const QString& family);

} // namespace faifocode::settings_fonts
