// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "MockProfiles.h"

#include <QWidget>

class QComboBox;
class QVBoxLayout;
class ProfileColors;
class ProfilePreview;
namespace faifo {
class Checkbox;
class SegmentedControl;
class TextArea;
class TextField;
} // namespace faifo

// The settings of one profile. Every change applies as it is made, as in the app's Settings.
class ProfileForm final : public QWidget {
    Q_OBJECT

  public:
    explicit ProfileForm(QWidget* parent = nullptr);
    void setProfile(const QString& id);

  private:
    void addHeading(const QString& text);
    void addRow(const QString& label, QWidget* control, const QString& help = {});
    void show(const MockProfile& profile);
    void save();

    QString id_;
    bool showing_ = false;
    QVBoxLayout* rows_;
    ProfilePreview* preview_;
    faifo::TextField* name_;
    faifo::Checkbox* isDefault_;
    QComboBox* family_;
    QComboBox* size_;
    QComboBox* lineHeight_;
    QComboBox* scheme_;
    ProfileColors* colors_;
    faifo::SegmentedControl* cursor_;
    faifo::Checkbox* blink_;
    QComboBox* scrollback_;
    faifo::Checkbox* restoreScrollback_;
    faifo::TextField* command_;
    QComboBox* folder_;
    faifo::TextField* customFolder_;
    QWidget* customFolderRow_;
    faifo::TextArea* environment_;
    QComboBox* onExit_;
};
