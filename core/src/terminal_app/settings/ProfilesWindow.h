#pragma once

#include <QWidget>

class QScrollArea;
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
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

  private:
    void build();
    // Under the profiles: what holds for all of them.
    [[nodiscard]] QWidget* createFooter();
    void fitForm();
    // The width beside the form: the profile list and the form's scroll bar.
    [[nodiscard]] int widthBesideForm() const;
    void reload(const QString& id);
    void updateActions(const QString& id);
    void confirmRemoval();

    QWidget* content_{nullptr};
    ProfileListView* list_{nullptr};
    ProfileForm* form_{nullptr};
    QWidget* side_{nullptr};
    QWidget* footer_{nullptr};
    QScrollArea* scroll_{nullptr};
    faifo::IconButton* remove_{nullptr};
    faifo::IconButton* up_{nullptr};
    faifo::IconButton* down_{nullptr};
};

} // namespace faifocode
