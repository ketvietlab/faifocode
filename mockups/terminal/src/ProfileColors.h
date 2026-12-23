// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "MockProfiles.h"

#include <QWidget>

class QAbstractButton;

// The terminal's four roles and 16 ANSI colours as swatches. A swatch opens the colour picker;
// a colour of the profile's own is marked and can be reset to the scheme's.
class ProfileColors final : public QWidget {
    Q_OBJECT

  public:
    explicit ProfileColors(QWidget* parent = nullptr);
    void setProfile(const MockProfile& profile);

  signals:
    void colorsChanged(const QMap<QString, QString>& colors);

  private:
    QAbstractButton* addSwatch(const QString& role, const QString& label);
    void pick(const QString& role, const QString& label);

    MockProfile profile_;
    QMap<QString, QAbstractButton*> swatches_;
    QWidget* reset_;
};
