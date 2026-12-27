// A line of the sidebar tree that folds what is under it: "Members (n)" of a team and
// "Agents (n)" of a conversation. The whole line is the button; while folded it carries the
// marks of what it hides.
#pragma once

#include "workspace/SidebarStatusMarks.h"

#include <QAbstractButton>

namespace faifocode {

class SidebarFoldRow final : public QAbstractButton {
    Q_OBJECT
  public:
    explicit SidebarFoldRow(QWidget* parent);

    // The level whose mark column takes the chevron and whose title column takes the text.
    void setLevel(int level);
    [[nodiscard]] int level() const { return level_; }
    // The label, its count and whether it is unfolded. `action` says what a press does.
    void present(const QString& text, int count, bool expanded, const QString& action);
    // Marks of a folded line; none when it is unfolded. A line too narrow for all of them and
    // its whole label drops the lightest first; the words still say all.
    void setSummary(const SidebarStatusSummary& summary);
    [[nodiscard]] QString label() const { return action_; }
    [[nodiscard]] QString text() const { return text_; }
    [[nodiscard]] int count() const { return count_; }
    [[nodiscard]] QString displayText() const;
    [[nodiscard]] bool isExpanded() const { return expanded_; }
    [[nodiscard]] QRect textRect() const;
    // The room the whole label takes.
    [[nodiscard]] int textWidth() const;
    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

  protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool event(QEvent* event) override;

  private:
    void applyRecipe();
    void placeMarks();
    void updateAccessibility();
    [[nodiscard]] QFont textFont() const;

    SidebarStatusMarks* marks_;
    // Every mark of the folded line, heaviest first, drawn or not.
    QVector<SidebarStatusMarks::Mark> all_;
    QString text_;
    QString action_;
    QString words_;
    int count_{0};
    int level_{1};
    bool expanded_{false};
};

} // namespace faifocode
