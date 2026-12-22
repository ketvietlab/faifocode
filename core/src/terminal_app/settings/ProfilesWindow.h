#pragma once

#include <QWidget>

namespace faifo {
class IconButton;
} // namespace faifo

namespace faifocode {

class ProfileForm;
class ProfileListView;

// FaifoTerm's Settings window (Command+comma): the profiles beside the selected one's settings.
// One window serves every terminal window.
class ProfilesWindow final : public QWidget {
    Q_OBJECT

  public:
    static void showWindow(const QString& profileId = {});
    explicit ProfilesWindow(QWidget* parent = nullptr);
    void select(const QString& id);

  protected:
    void closeEvent(QCloseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

  private:
    void build();
    void reload(const QString& id);
    void updateActions(const QString& id);
    void confirmRemoval();

    QWidget* content_{nullptr};
    ProfileListView* list_{nullptr};
    ProfileForm* form_{nullptr};
    QWidget* side_{nullptr};
    faifo::IconButton* remove_{nullptr};
    faifo::IconButton* up_{nullptr};
    faifo::IconButton* down_{nullptr};
};

} // namespace faifocode
