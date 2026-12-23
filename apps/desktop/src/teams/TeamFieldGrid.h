#pragma once

#include <QLayout>
#include <QList>
#include <QStringList>
#include <QWidget>

class QLabel;

namespace faifo {
class Checkbox;
} // namespace faifo

namespace faifocode {

// The columns of a team form: four, two or one of equal width, as many as fit. An item takes one
// or two of them. A grid inside an item of two columns lines up with the columns around it.
class TeamFieldGrid final : public QLayout {
    Q_OBJECT

  public:
    explicit TeamFieldGrid(QWidget* parent, int most = 4);
    ~TeamFieldGrid() override;

    void add(QWidget* widget, int span = 1);
    // The columns a grid of this width has.
    [[nodiscard]] int columns(int width) const;

    void addItem(QLayoutItem* item) override;
    [[nodiscard]] int count() const override { return static_cast<int>(items_.size()); }
    [[nodiscard]] QLayoutItem* itemAt(int index) const override;
    QLayoutItem* takeAt(int index) override;
    [[nodiscard]] Qt::Orientations expandingDirections() const override { return Qt::Horizontal; }
    [[nodiscard]] bool hasHeightForWidth() const override { return true; }
    [[nodiscard]] int heightForWidth(int width) const override;
    void setGeometry(const QRect& rect) override;
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSize() const override;

  private:
    struct Cell {
        QLayoutItem* item{nullptr};
        int span{1};
    };
    int place(const QRect& rect, bool apply) const;

    QList<Cell> items_;
    int most_;
};

// Text of a form: a label, a line of help or an error, at the kit's sizes and colours, following
// the theme and the zoom.
enum class TeamFormText { Label, Help, Error, Heading, Caption };
void styleTeamFormText(QLabel* label, TeamFormText kind);

// A small "i" beside a label. Its tooltip shows on hover and on keyboard focus, and a screen
// reader gets the same words as the button's description.
[[nodiscard]] QWidget* teamInfoButton(const QString& name, const QString& info, QWidget* parent);
void setTeamInfo(QWidget* button, const QString& info);

// The width a kit select needs to show each of `labels` whole in `font`.
[[nodiscard]] int teamSelectWidth(const QStringList& labels, const QFont& font);

// One cell of the grid: the label above the control, then one line of help or the error in its
// place. Unlike faifo::FieldRow it leaves the control its own width, so a number gets a box for
// a number. What few people need goes behind the label's info button.
class TeamField final : public QWidget {
    Q_OBJECT

  public:
    // `fill` gives the control the whole width: a name, a branch, a goal.
    TeamField(const QString& label, QWidget* control, bool fill, QWidget* parent = nullptr);

    void setInfo(const QString& name, const QString& info);
    // Gives the control a width of its own, in unscaled pixels: a box for a number.
    void setControlWidth(int width);
    void setHelp(const QString& help);
    void setError(const QString& error);
    [[nodiscard]] QString error() const { return error_; }
    [[nodiscard]] QString note() const;
    [[nodiscard]] QWidget* control() const { return control_; }

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    void refresh();
    void applyMetrics();
    void fitControl();

    QLabel* label_;
    QWidget* control_;
    QWidget* info_{nullptr};
    QLabel* note_;
    QLayout* title_;
    int controlWidth_{0};
    QString help_;
    QString error_;
};

// A checkbox with one line about it.
class TeamCheck final : public QWidget {
    Q_OBJECT

  public:
    TeamCheck(faifo::Checkbox* box, const QString& description, QWidget* parent = nullptr);
    void setDescription(const QString& description);

  private:
    void applyMetrics();

    faifo::Checkbox* box_;
    QLabel* note_;
};

} // namespace faifocode
