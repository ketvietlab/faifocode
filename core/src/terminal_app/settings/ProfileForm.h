#pragma once

#include "terminal/TerminalProfile.h"

#include <QWidget>

class QComboBox;
class QVBoxLayout;
namespace faifo {
class Checkbox;
class FieldRow;
class SegmentedControl;
class TextArea;
class TextField;
} // namespace faifo

namespace faifocode {

class ProfileColors;
class ProfilePreview;

// The settings of one profile. Every change applies as it is made, as in the app's Settings.
class ProfileForm final : public QWidget {
    Q_OBJECT

  public:
    explicit ProfileForm(QWidget* parent = nullptr);
    void setProfile(const QString& id);
    // Puts the labels above their controls when `width` is too narrow for both side by side.
    void fitWidth(int width);
    // Measures the form again, and returns the least width it needs with its labels above.
    int measure();
    [[nodiscard]] int sideBySideWidth() const { return sideBySideWidth_; }
    // Saves a text field that is still being edited.
    void save();

  private:
    void setStacked(bool stacked);
    void addHeading(const QString& text);
    faifo::FieldRow* addRow(const QString& label, QWidget* control, const QString& help = {});
    void display(const TerminalProfile& profile);
    void showProblems(const TerminalProfile& profile);
    [[nodiscard]] QStringList environmentLines() const;

    QString id_;
    bool showing_ = false;
    int sideBySideWidth_{0};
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
    faifo::FieldRow* customFolderRow_;
    faifo::TextArea* environment_;
    faifo::FieldRow* environmentRow_;
    QComboBox* onExit_;
};

} // namespace faifocode
