// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "MockProfiles.h"
#include "ui/theme/ColorScheme.h"

#include <QWidget>

// The profile's colours: the scheme it names, or the app's, with the profile's overrides.
[[nodiscard]] faifocode::ColorScheme profileScheme(const MockProfile& profile);

// A few lines of sample output drawn as a tab with this profile draws them.
class ProfilePreview final : public QWidget {
    Q_OBJECT

  public:
    explicit ProfilePreview(QWidget* parent = nullptr);
    void setProfile(const MockProfile& profile);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    MockProfile profile_;
};
