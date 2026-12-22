#pragma once

#include "terminal/TerminalProfile.h"

#include <QWidget>

class QAbstractButton;

namespace faifocode {

// The terminal's four roles and 16 ANSI colors as swatches. A swatch opens the color picker;
// a color of the profile's own is marked and can be reset to the scheme's.
class ProfileColors final : public QWidget {
    Q_OBJECT

  public:
    explicit ProfileColors(QWidget* parent = nullptr);
    void setProfile(const TerminalProfile& profile);

  signals:
    void colorsChanged(const QMap<QString, QString>& colors);

  private:
    QAbstractButton* addSwatch(const QString& role, const QString& label);
    void pick(const QString& role, const QString& label);

    TerminalProfile profile_;
    QMap<QString, QAbstractButton*> swatches_;
    QWidget* reset_;
};

} // namespace faifocode
