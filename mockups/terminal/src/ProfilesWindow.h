// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QWidget>

class ProfileForm;
class ProfileListView;
namespace faifo {
class IconButton;
}

// FaifoTerm's Settings window (Command+comma): the profiles beside the selected one's settings.
// One window serves every terminal window.
class ProfilesWindow final : public QWidget {
    Q_OBJECT

  public:
    static void showWindow(const QString& profileId = {});
    explicit ProfilesWindow(QWidget* parent = nullptr);
    void select(const QString& id);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    void reload(const QString& id);
    void updateActions(const QString& id);
    void confirmRemoval();

    ProfileListView* list_;
    ProfileForm* form_;
    QWidget* side_;
    QWidget* footer_; // What holds for every profile.
    faifo::IconButton* remove_;
    faifo::IconButton* up_;
    faifo::IconButton* down_;
};
